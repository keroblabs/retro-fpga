// Native integration test using the actual Pico SDK-pinned lwIP raw TCP stack.
// Only the netif is virtual; the production server and console are unchanged.
#include "telnet_server.h"
#include "lwip/init.h"
#include "lwip/ip4.h"
#include "lwip/netif.h"
#include "lwip/tcp.h"
#include "lwip/timeouts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"%d: %s\n",__LINE__,#x); exit(1); } } while (0)
static uint32_t millis;
static struct netif n;
static struct tcp_pcb *peer;
static bool connected, eof, available=true, hold_credit;
static unsigned received_credit;
static char reply[16384];
static size_t reply_len;
static firmware_app_t app;
static console_context_t ctx={.app=&app,.speed=100,.ip="192.168.3.2",
                              .mask="255.255.255.0",.gateway="192.168.3.1"};

u32_t sys_now(void) { return millis; }
unsigned int lwip_port_rand(void) { return 12345; }
static err_t unused_output(struct netif *ni, struct pbuf *p, const ip4_addr_t *ip)
{ (void)ni; (void)p; (void)ip; return ERR_RTE; }
static err_t init_netif(struct netif *ni)
{
    ni->name[0]='t'; ni->name[1]='0'; ni->mtu=1500; ni->output=unused_output;
    return ERR_OK;
}
static void peer_error(void *arg,err_t err)
{ (void)arg; (void)err; peer=NULL; connected=false; eof=true; }
static err_t peer_rx(void *arg,struct tcp_pcb *pcb,struct pbuf *p,err_t err)
{
    (void)arg;
    CHECK(err==ERR_OK);
    if (!p) {
        eof=true; connected=false; peer=NULL;
        CHECK(tcp_close(pcb)==ERR_OK);
        return ERR_OK;
    }
    CHECK(reply_len+p->tot_len<sizeof reply);
    CHECK(pbuf_copy_partial(p,reply+reply_len,p->tot_len,0)==p->tot_len);
    reply_len+=p->tot_len; reply[reply_len]=0;
    if (hold_credit) received_credit+=p->tot_len;
    else tcp_recved(pcb,p->tot_len);
    pbuf_free(p);
    return ERR_OK;
}
static err_t peer_connected(void *arg,struct tcp_pcb *pcb,err_t err)
{ (void)arg; (void)pcb; CHECK(err==ERR_OK); connected=true; return ERR_OK; }
static void pump(unsigned count)
{
    for (unsigned i=0;i<count;i++) {
        millis+=10; ctx.now=(uint64_t)millis*1000;
        sys_check_timeouts();
        netif_poll(&n);
        telnet_server_task(&ctx,available);
        netif_poll(&n);
    }
}
static void connect_peer(void)
{
    CHECK(!peer);
    connected=eof=false; reply_len=0; reply[0]=0;
    peer=tcp_new();
    CHECK(peer);
    tcp_recv(peer,peer_rx); tcp_err(peer,peer_error); tcp_nagle_disable(peer);
    CHECK(tcp_connect(peer,netif_ip_addr4(&n),CONSOLE_PORT,peer_connected)==ERR_OK);
    pump(100);
    CHECK(connected && strstr(reply,"apple> "));
}
static void send_bytes(const char *s,size_t len)
{
    CHECK(peer && tcp_write(peer,s,(u16_t)len,TCP_WRITE_FLAG_COPY)==ERR_OK);
    CHECK(tcp_output(peer)==ERR_OK);
}
static void clear_reply(void) { reply_len=0; reply[0]=0; }
int main(void)
{
    lwip_init();
    ip4_addr_t ip,mask,gw;
    IP4_ADDR(&ip,192,168,3,2); IP4_ADDR(&mask,255,255,255,0); IP4_ADDR(&gw,192,168,3,1);
    CHECK(netif_add(&n,&ip,&mask,&gw,NULL,init_netif,ip4_input));
    netif_set_default(&n); netif_set_up(&n); netif_set_link_up(&n);
    app.diag.stage=APP_DOWNLOAD_COMPLETE;
    pump(1);
    connect_peer();
    clear_reply();
    send_bytes("\xff\xfb",2); pump(3);
    send_bytes("\x1f" "hel",4); pump(3);
    send_bytes("p\r\nstatus\n",10); pump(100);
    CHECK((uint8_t)reply[0]==255 && (uint8_t)reply[1]==254 && (uint8_t)reply[2]==31);
    CHECK(strstr(reply+3,"List commands") && strstr(reply+3,"192.168.3.2"));

    // Withhold TCP receive credit to fill the window and force output to
    // wait across scheduler passes. All pipelined replies must survive.
    clear_reply(); hold_credit=true;
    // Send enough complete commands for significantly more than TCP_WND.
    char many[100];
    for (unsigned i=0;i<20;i++) memcpy(many+5*i,"help\n",5);
    send_bytes(many,sizeof many); pump(100);
    CHECK(received_credit>0 && received_credit<=TCP_WND);
    hold_credit=false;
    tcp_recved(peer,(u16_t)received_credit); received_credit=0;
    pump(400);
    unsigned prompts=0;
    for (char *p=reply; (p=strstr(p,"apple> ")); p+=7) prompts++;
    CHECK(prompts==20);

    clear_reply();
    send_bytes("reset\nstatus\n",13); pump(20);
    CHECK(app.remote_reset==APP_REMOTE_RESET_PENDING && strstr(reply,"requested"));
    CHECK(!strstr(reply,"guard elapsed") && !strstr(reply,"Apple service"));
    app.remote_reset=APP_REMOTE_RESET_DONE; pump(100);
    CHECK(strstr(reply,"guard elapsed") && strstr(reply,"Apple service"));
    clear_reply();
    send_bytes("quit\n",5); pump(100);
    CHECK(strstr(reply,"Bye") && eof && !peer);

    connect_peer();
    available=false; pump(100); CHECK(eof && !peer);
    available=true; pump(1); connect_peer();
    tcp_abort(peer); peer=NULL; pump(100); // abrupt disconnect
    connect_peer();
    puts("Pinned lwIP Telnet integration passed");
    return 0;
}
