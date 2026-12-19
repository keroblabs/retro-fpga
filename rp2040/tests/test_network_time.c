// Production NTP client over the exact pinned lwIP stack, with a virtual
// IPv4 link and synthetic server. No external network/account required.
#include "network_time.h"
#include "lwip/init.h"
#include "lwip/ip4.h"
#include "lwip/netif.h"
#include "lwip/dhcp.h"
#include "lwip/dns.h"
#include "lwip/timeouts.h"
#include "lwip/udp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"%d: %s\n",__LINE__,#x); exit(1); } } while (0)
static struct netif n;
static uint32_t ms;
static ip4_addr_t ip, mask, gw;
static bool up=true;
static unsigned requests, dns_requests;
enum { VALID, BAD_ORIGIN, UNSYNCED, BAD_STRATUM, NO_REPLY } response;
u32_t sys_now(void) { return ms; }
unsigned int lwip_port_rand(void) { static unsigned r=12345; return ++r; }
static err_t unused_output(struct netif *ni,struct pbuf *p,const ip4_addr_t *dest)
{ (void)ni; (void)p; (void)dest; return ERR_RTE; }
static err_t init_netif(struct netif *ni)
{ ni->name[0]='t'; ni->name[1]='n'; ni->mtu=1500; ni->output=unused_output; return ERR_OK; }
static void tx(struct udp_pcb *pcb,const ip_addr_t *addr,u16_t port,const uint8_t *data,unsigned len)
{
    struct pbuf *p=pbuf_alloc(PBUF_TRANSPORT,(u16_t)len,PBUF_RAM);
    CHECK(p && pbuf_take(p,data,(u16_t)len)==ERR_OK);
    CHECK(udp_sendto(pcb,p,addr,port)==ERR_OK);
    pbuf_free(p);
}
static void ntp_rx(void *arg,struct udp_pcb *pcb,struct pbuf *p,const ip_addr_t *addr,u16_t port)
{
    (void)arg;
    uint8_t msg[48]={0}, req[48];
    CHECK(p->tot_len==48 && pbuf_copy_partial(p,req,48,0)==48 && req[0]==0x23);
    pbuf_free(p); requests++;
    if (response==NO_REPLY) return;
    msg[0]=response==UNSYNCED?0xe4:0x24;
    msg[1]=response==BAD_STRATUM?16:2;
    memcpy(msg+24,req+40,8);
    if (response==BAD_ORIGIN) msg[31]^=1;
    // 2026-12-19 19:00:00 UTC (NTP era 0) plus .5 s.
    uint32_t t=UINT32_C(4006695600);
    for (unsigned i=0;i<4;i++) msg[40+i]=(uint8_t)(t>>(24-8*i));
    msg[44]=0x80;
    tx(pcb,addr,port,msg,sizeof msg);
}
static void dns_rx(void *arg,struct udp_pcb *pcb,struct pbuf *p,const ip_addr_t *addr,u16_t port)
{
    (void)arg;
    uint8_t msg[512];
    unsigned len=p->tot_len;
    CHECK(len+16<sizeof msg && pbuf_copy_partial(p,msg,(u16_t)len,0)==len);
    pbuf_free(p); dns_requests++;
    // Respond with one A record pointing at the same virtual interface.
    msg[2]=0x81; msg[3]=0x80; msg[6]=0; msg[7]=1;
    const uint8_t answer[]={0xc0,0x0c,0,1,0,1,0,0,0,30,0,4,192,168,9,2};
    memcpy(msg+len,answer,sizeof answer);
    tx(pcb,addr,port,msg,len+sizeof answer);
}
static void pump(unsigned count)
{
    for (unsigned i=0;i<count;i++) {
        ms+=10;
        network_time_tick((uint64_t)ms*1000u);
        sys_check_timeouts();
        netif_poll(&n);
        network_time_task(up,&ip);
        netif_poll(&n);
    }
}
static void link_restart(void)
{ up=false; pump(1); up=true; pump(10); }
int main(void)
{
    network_clock_t c={0};
    uint64_t utc;
    char text[96];
    CHECK(!network_clock_read(&c,0,&utc));
    CHECK(!network_clock_sync(&c,0,0,0));
    CHECK(network_clock_sync(&c,1000,UINT32_C(4006695600),UINT32_C(0x80000000)));
    CHECK(network_clock_read(&c,501000,&utc));
    CHECK(utc==UINT64_C(1797706801000000));
    network_clock_format(utc,text,sizeof text);
    CHECK(!strcmp(text,"2026-12-19 19:00:01 UTC"));
    CHECK(network_clock_sync(&c,0,1,0));
    CHECK(network_clock_read(&c,0,&utc));
    network_clock_format(utc,text,sizeof text);
    CHECK(!strcmp(text,"2036-02-07 06:28:17 UTC"));
    network_clock_format(UINT64_C(1709251199000000),text,sizeof text);
    CHECK(!strcmp(text,"2024-02-29 23:59:59 UTC"));

    lwip_init();
    IP4_ADDR(&ip,192,168,9,2); IP4_ADDR(&mask,255,255,255,0); IP4_ADDR(&gw,192,168,9,1);
    CHECK(netif_add(&n,&ip,&mask,&gw,NULL,init_netif,ip4_input));
    netif_set_default(&n); netif_set_up(&n); netif_set_link_up(&n);
    struct udp_pcb *ntp=udp_new(), *dns=udp_new();
    CHECK(ntp && dns && udp_bind(ntp,IP_ADDR_ANY,123)==ERR_OK &&
          udp_bind(dns,IP_ADDR_ANY,53)==ERR_OK);
    udp_recv(ntp,ntp_rx,NULL); udp_recv(dns,dns_rx,NULL);
    ip_addr_t dns_addr; ip_addr_copy_from_ip4(dns_addr,ip); dns_setserver(0,&dns_addr);
    // No DHCP NTP option: resolve the default hostname via actual lwIP DNS.
    response=BAD_ORIGIN; pump(20);
    CHECK(dns_requests==1 && requests==1);
    CHECK(!network_time_read((uint64_t)ms*1000,&utc));
    response=UNSYNCED; link_restart();
    CHECK(!network_time_read((uint64_t)ms*1000,&utc));
    response=BAD_STRATUM; link_restart();
    CHECK(!network_time_read((uint64_t)ms*1000,&utc));
    // DHCP option 42 overrides the DNS fallback.
    dhcp_set_ntp_servers(1,&ip); response=VALID; link_restart();
    CHECK(network_time_read((uint64_t)ms*1000,&utc));
    network_time_status(text,sizeof text);
    CHECK(strstr(text,"UTC (NTP, age"));
    const uint64_t before=utc; up=false; pump(200);
    CHECK(network_time_read((uint64_t)ms*1000,&utc) && utc==before+2000000);
    network_time_status(text,sizeof text); CHECK(strstr(text,"holdover"));
    // Link returns and requests time immediately, no CPU involvement.
    up=true; pump(20); network_time_status(text,sizeof text);
    CHECK(strstr(text,"UTC (NTP, age"));
    // Unresponsive DHCP NTP triggers an automatic DNS fallback and retry.
    response=NO_REPLY; link_restart();
    const unsigned last_requests=requests;
    pump(600); // five-second response deadline expires
    response=VALID;
    pump(1500); // fifteen-second retry delay expires
    CHECK(requests>last_requests);
    CHECK(network_time_read((uint64_t)ms*1000,&utc));
    // Initial synthetic sample is .5 s into the second; after resync the
    // clock must be back near that value, not carrying the 20 s holdover.
    CHECK(utc>=UINT64_C(1797706800000000) && utc<UINT64_C(1797706803000000));
    network_time_status(text,sizeof text); CHECK(strstr(text,"UTC (NTP, age"));
    puts("NTP clock, validation, DHCP, DNS, holdover, reconnect and retry passed");
    return 0;
}
