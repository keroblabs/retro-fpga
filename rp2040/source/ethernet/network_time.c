#include "network_time.h"
#include "lwip/dns.h"
#include "lwip/udp.h"
#include "lwip/dhcp.h"
#include <stdio.h>
#include <string.h>

#ifndef RETRO_NTP_SERVER
#define RETRO_NTP_SERVER "pool.ntp.org"
#endif
enum { NTP_PORT=123, NTP_SIZE=48 };
enum { IDLE, DNS_WAIT, REPLY_WAIT };
static struct udp_pcb *pcb;
static network_clock_t utc_clock;
static uint64_t now, next, deadline;
static ip4_addr_t local_ip, dhcp_server;
static ip_addr_t server;
static uint8_t token[8];
static unsigned state;
static bool online, dns_pending, dns_current, prefer_dhcp=true;
static const char *detail="waiting for network";

static void put32(uint8_t *p, uint32_t v)
{
    p[0]=(uint8_t)(v>>24); p[1]=(uint8_t)(v>>16);
    p[2]=(uint8_t)(v>>8); p[3]=(uint8_t)v;
}
static uint32_t get32(const uint8_t *p)
{
    return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];
}

void network_time_tick(uint64_t now_us) { now=now_us; }

bool network_time_read(uint64_t now_us, uint64_t *unix_us)
{
    return network_clock_read(&utc_clock,now_us,unix_us);
}

void network_time_status(char *out, size_t size)
{
    // Called by the Ethernet scheduler on every pass, but calendar formatting
    // is expensive on the RP2040. Refresh only on a state/second change.
    static char cached[96];
    static uint64_t last_second=UINT64_MAX, last_anchor;
    static const char *last_detail;
    static bool last_online;
    const uint64_t second=now/1000000u;
    if (last_second!=second || last_detail!=detail ||
        last_anchor!=utc_clock.anchor_us || last_online!=online) {
        last_second=second; last_detail=detail;
        last_anchor=utc_clock.anchor_us; last_online=online;
        uint64_t utc;
        if (!network_time_read(now,&utc)) {
            snprintf(cached,sizeof cached,"not synchronized (%s)",detail);
        } else {
            char stamp[32];
            network_clock_format(utc,stamp,sizeof stamp);
            const uint64_t age=(now-utc_clock.anchor_us)/1000000u;
            snprintf(cached,sizeof cached,"%s (%s, age %lus)",stamp,
                     online && age<7200u?"NTP":"holdover",(unsigned long)age);
        }
    }
    if (size) {
        size_t len=strlen(cached);
        if (len>=size) len=size-1;
        memcpy(out,cached,len); out[len]=0;
    }
}

// DHCP option 42. A missing option clears the previous lease's server.
// lwIP calls this while processing the ACK (including lease renewal).
void dhcp_set_ntp_servers(u8_t count, const ip4_addr_t *servers)
{
    ip4_addr_t next_server={0};
    if (count) next_server=servers[0];
    if (!ip4_addr_cmp(&dhcp_server,&next_server)) {
        dhcp_server=next_server;
        prefer_dhcp=true;
        // Apply at the next attempt; do not mutate a request in flight.
        if (state==IDLE) next=now;
    }
}

static void retry(const char *why, uint64_t delay_us)
{
    detail=why; state=IDLE; next=now+delay_us;
    prefer_dhcp=!prefer_dhcp; // alternate with DNS fallback on failures
}

static void receive(void *arg, struct udp_pcb *p, struct pbuf *buf,
                    const ip_addr_t *from, u16_t port)
{
    (void)arg; (void)p;
    uint8_t msg[NTP_SIZE];
    const bool candidate=online && state==REPLY_WAIT && port==NTP_PORT &&
        ip_addr_cmp(from,&server) && buf->tot_len>=NTP_SIZE &&
        pbuf_copy_partial(buf,msg,NTP_SIZE,0)==NTP_SIZE;
    pbuf_free(buf);
    if (!candidate || memcmp(msg+24,token,sizeof token)) return;
    const unsigned version=(msg[0]>>3)&7u;
    // Reject unsynchronized (LI=3), non-server and invalid-stratum replies.
    // Stratum zero is a Kiss-o'-Death: do not immediately query again.
    if ((msg[0]&7u)!=4u || (version!=3u && version!=4u)) return;
    if (!msg[1]) { retry("server rate limit/denial",UINT64_C(60000000)); return; }
    if ((msg[0]>>6)==3u || msg[1]>15u ||
        !network_clock_sync(&utc_clock,now,get32(msg+40),get32(msg+44))) {
        retry("invalid server time",UINT64_C(30000000)); return;
    }
    detail="synchronized"; state=IDLE; next=now+UINT64_C(3600000000);
    prefer_dhcp=true;
}

static void send_request(const ip_addr_t *addr)
{
    if (!online || ip_addr_isany(addr)) { retry("no NTP server",UINT64_C(30000000)); return; }
    uint8_t msg[NTP_SIZE]={0};
    msg[0]=0x23; // LI=0, NTP v4, client mode
    msg[2]=6;
    // Transmit timestamp doubles as a per-request nonce. The server echoes
    // it in originate timestamp. Before sync use a plausible epoch plus
    // uptime; randomized fraction prevents predictable replay.
    uint64_t utc;
    if (!network_time_read(now,&utc)) utc=UINT64_C(1704067200000000)+now;
    put32(token,(uint32_t)(utc/1000000u+UINT64_C(2208988800)));
    put32(token+4,LWIP_RAND());
    memcpy(msg+40,token,sizeof token);
    struct pbuf *buf=pbuf_alloc(PBUF_TRANSPORT,NTP_SIZE,PBUF_RAM);
    if (!buf) { retry("NTP buffer unavailable",UINT64_C(30000000)); return; }
    server=*addr;
    err_t result=pbuf_take(buf,msg,sizeof msg);
    if (result==ERR_OK) result=udp_sendto(pcb,buf,addr,NTP_PORT);
    pbuf_free(buf);
    if (result!=ERR_OK) { retry("NTP send failed",UINT64_C(30000000)); return; }
    state=REPLY_WAIT; deadline=now+UINT64_C(5000000); detail="waiting for NTP reply";
}

static void dns_found(const char *name, const ip_addr_t *addr, void *arg)
{
    (void)name; (void)arg;
    dns_pending=false;
    // A DNS callback may arrive after link/address loss. It must never
    // start a request belonging to an obsolete lease or dereference PCB.
    if (!dns_current || !online || state!=DNS_WAIT) return;
    dns_current=false;
    if (addr) send_request(addr);
    else retry("NTP DNS lookup failed",UINT64_C(30000000));
}

void network_time_task(bool available, const ip4_addr_t *local)
{
    if (!available || !online || !ip4_addr_cmp(local,&local_ip)) {
        if (pcb) { udp_remove(pcb); pcb=NULL; }
        dns_current=false; state=IDLE;
        online=available; local_ip=*local; next=now; prefer_dhcp=true;
        detail=available?"waiting for NTP":"waiting for network";
        if (!available) return;
    }
    if (!pcb) {
        pcb=udp_new_ip_type(IPADDR_TYPE_V4);
        if (!pcb) { detail="NTP socket unavailable"; return; }
        udp_recv(pcb,receive,NULL);
    }
    if (state==REPLY_WAIT && now>=deadline) {
        retry("NTP reply timed out",UINT64_C(15000000));
    }
    if (state!=IDLE || dns_pending || now<next) return;
    if (prefer_dhcp && !ip4_addr_isany_val(dhcp_server)) {
        ip_addr_t addr;
        ip_addr_copy_from_ip4(addr,dhcp_server);
        send_request(&addr);
        return;
    }
    ip_addr_t addr;
    const err_t err=dns_gethostbyname(RETRO_NTP_SERVER,&addr,dns_found,NULL);
    if (err==ERR_OK) send_request(&addr);
    else if (err==ERR_INPROGRESS) {
        dns_pending=dns_current=true; state=DNS_WAIT; detail="resolving NTP server";
    } else retry("NTP DNS unavailable",UINT64_C(30000000));
}
