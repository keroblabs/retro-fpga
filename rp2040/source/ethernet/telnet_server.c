#include "telnet_server.h"
#include "lwip/tcp.h"
#include <string.h>

// One session; bounded memory and per-pass work. TCP receive credit is
// returned only when input is consumed, and TCP owns copied output until ACK.
enum { INPUT_SIZE=TCP_WND, INPUT_BUDGET=64, OUTPUT_BUDGET=256 };
static struct tcp_pcb *listener, *client;
static console_t console;
static uint8_t input[INPUT_SIZE];
static size_t rd, wr, used;
static bool peer_closed;
static char active_ip[16], active_netmask[16];
static ip4_addr_t active_address, active_mask;
static uint64_t next_listen;

static void clear_client(void)
{
    client=NULL;
    rd=wr=used=0;
    peer_closed=false;
}

static void on_error(void *arg, err_t err)
{
    (void)arg; (void)err;
    // lwIP has already released the PCB.
    clear_client();
}

static void abort_client(void)
{
    if (!client) return;
    struct tcp_pcb *pcb=client;
    tcp_err(pcb,NULL);
    tcp_recv(pcb,NULL);
    clear_client();
    tcp_abort(pcb);
}

static err_t on_receive(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    (void)arg;
    if (err!=ERR_OK) return err;
    if (!p) { peer_closed=true; return ERR_OK; }
    if (p->tot_len>INPUT_SIZE-used) return ERR_MEM; // lwIP retains p.
    size_t first=INPUT_SIZE-wr;
    if (first>p->tot_len) first=p->tot_len;
    pbuf_copy_partial(p,input+wr,(u16_t)first,0);
    size_t rest=p->tot_len-first;
    if (rest) pbuf_copy_partial(p,input,(u16_t)rest,(u16_t)first);
    wr=(wr+p->tot_len)%INPUT_SIZE;
    used+=p->tot_len;
    pbuf_free(p);
    // tcp_recved() intentionally deferred until task consumes bytes.
    (void)pcb;
    return ERR_OK;
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)arg;
    if (err!=ERR_OK || !pcb) return err;
    if (client || !active_ip[0] ||
        !IP_IS_V4(&pcb->remote_ip) ||
        !ip4_addr_netcmp(ip_2_ip4(&pcb->remote_ip),&active_address,&active_mask)) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    client=pcb;
    rd=wr=used=0; peer_closed=false;
    console_init(&console);
    tcp_nagle_disable(pcb);
    // Preserve the active console over default-priority connection attempts.
    tcp_setprio(pcb,TCP_PRIO_MAX);
    tcp_err(pcb,on_error);
    tcp_recv(pcb,on_receive);
    return ERR_OK;
}

static void start_listener(void)
{
    struct tcp_pcb *pcb=tcp_new_ip_type(IPADDR_TYPE_V4);
    if (!pcb) return;
    if (tcp_bind(pcb,IP_ADDR_ANY,CONSOLE_PORT)!=ERR_OK) {
        tcp_abort(pcb); return;
    }
    listener=tcp_listen_with_backlog(pcb,1);
    if (!listener) { tcp_abort(pcb); return; }
    tcp_accept(listener,on_accept);
}

static void close_client(void)
{
    // Detach callbacks before close: PCB may outlive the session while FIN
    // is acknowledged. In ERR_MEM case the PCB remains valid for retry.
    struct tcp_pcb *pcb=client;
    tcp_recv(pcb,NULL);
    tcp_err(pcb,NULL);
    if (tcp_close(pcb)==ERR_OK) clear_client();
    else {
        tcp_recv(pcb,on_receive);
        tcp_err(pcb,on_error);
    }
}

void telnet_server_task(const console_context_t *ctx, bool available)
{
    if (!available || strcmp(active_ip,ctx->ip) ||
        strcmp(active_netmask,ctx->mask)) {
        abort_client(); // Old DHCP address / link is no longer usable.
        active_ip[0]=0;
        if (!available || !ip4addr_aton(ctx->ip,&active_address) ||
            !ip4addr_aton(ctx->mask,&active_mask) ||
            ip4_addr_isany_val(active_mask)) return;
        memcpy(active_ip,ctx->ip,sizeof active_ip);
        memcpy(active_netmask,ctx->mask,sizeof active_netmask);
    }
    if (!listener && ctx->now>=next_listen) {
        start_listener();
        next_listen=ctx->now+1000000u;
    }
    if (!client) return;

    console_poll(&console,ctx);
    unsigned consumed=0;
    while (used && consumed<INPUT_BUDGET && !console.waiting_reset && !console.waiting_cpu_debug &&
           console.output_off==console.output_len && !console.closing) {
        console_feed(&console,input[rd],ctx);
        rd=(rd+1)%INPUT_SIZE; used--; consumed++;
    }
    if (consumed) tcp_recved(client,(u16_t)consumed);
    if (console.closing && used) {
        // Ignore anything pipelined after quit, but return its window credit.
        tcp_recved(client,(u16_t)used);
        rd=wr; used=0;
    }
    size_t len=console.output_len-console.output_off;
    if (len>OUTPUT_BUDGET) len=OUTPUT_BUDGET;
    if (len>tcp_sndbuf(client)) len=tcp_sndbuf(client);
    if (len && tcp_write(client,console.output+console.output_off,
                         (u16_t)len,TCP_WRITE_FLAG_COPY)==ERR_OK)
        console.output_off+=len;
    // Retry unsent TCP data after bridge queue pressure, even when no
    // application bytes remain. lwIP handles retransmit and ordering.
    tcp_output(client);
    if (!console.waiting_reset && !console.waiting_cpu_debug && console.output_off==console.output_len &&
        (console.closing || (peer_closed && !used)))
        close_client();
}
