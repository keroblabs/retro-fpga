#include "ethernet.h"
#include "eth_protocol.h"
#include "eth_phy.h"
#include "telnet_server.h"
#include "network_time.h"
#include "hardware/spi.h"
#include "hardware/uart.h"
#include "pico/stdlib.h"
#include "lwip/init.h"
#include "lwip/netif.h"
#include "lwip/dhcp.h"
#include "lwip/etharp.h"
#include "lwip/timeouts.h"
#include "netif/ethernet.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

enum { SPI_RX=8, SPI_CS=9, SPI_SCK=10, SPI_TX=11, UART_TX=16,
       SPI_HZ=4000000, UART_BAUD=115200, TX_SLOTS=2 };

static struct netif netif;
static uint8_t txbuf[TX_SLOTS][ETH_FRAME_MAX], rxbuf[ETH_FRAME_MAX];
static uint16_t txlen[TX_SLOTS], txoff, rxlen, rxoff;
static unsigned txhead, txtail, txused, speed;
static uint32_t rx_frames, rx_drops, tx_frames, tx_drops, mdio_fail;
static bool prefer_rx = true;
static uint64_t next_phy, mdio_deadline, next_report, next_signature;
static bool mdio_pending;
static uint16_t phy_id1, bmsr, last_bmsr, last_physr;
static bool phy_reported;
static enum { WAIT_PHY, ID1, ID2, ADV, ADV_READ, GIG, GIG_READ, RESTART,
              BMSR_FIRST, BMSR_SECOND, PHYSR } phy_state;
static bool started, signature_ok, dhcp_running;

// UART logging is independent of the TinyUSB test image. No blocking on
// a slow terminal: drop complete log lines if the ring fills.
static char logbuf[1024];
static unsigned logread, logwrite;
static void log_line(const char *fmt, ...)
{
    char line[192];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    unsigned len = (unsigned)n < sizeof line ? (unsigned)n : sizeof line-1;
    if (len + 2 > (logread-logwrite-1u) % sizeof logbuf) return;
    for (unsigned i=0; i<len; i++) {
        logbuf[logwrite] = line[i];
        logwrite = (logwrite+1u) % sizeof logbuf;
    }
    logbuf[logwrite] = '\r'; logwrite = (logwrite+1u) % sizeof logbuf;
    logbuf[logwrite] = '\n'; logwrite = (logwrite+1u) % sizeof logbuf;
}
static void drain_log(void)
{
    for (unsigned i=0; i<32 && logread!=logwrite && uart_is_writable(uart0); i++) {
        uart_putc_raw(uart0, logbuf[logread]);
        logread = (logread+1u) % sizeof logbuf;
    }
}
static void select_spi(void)
{
    gpio_put(SPI_CS, 0);
    busy_wait_us_32(1);
}
static void deselect_spi(void)
{
    busy_wait_us_32(1);
    gpio_put(SPI_CS, 1);
    busy_wait_us_32(1);
}
static uint8_t read_reg(uint8_t reg)
{
    const uint8_t out[2] = {(uint8_t)(ETH_REG_READ|reg),0};
    uint8_t in[2];
    select_spi();
    spi_write_read_blocking(spi1, out, in, 2);
    deselect_spi();
    return in[1];
}
static void write_reg(uint8_t reg, uint8_t value)
{
    const uint8_t out[2] = {reg,value};
    select_spi();
    spi_write_blocking(spi1, out, 2);
    deselect_spi();
}
static uint16_t read16(uint8_t reg)
{
    uint16_t low = read_reg(reg);
    return low | ((uint16_t)read_reg(reg+1) << 8);
}
static void write16(uint8_t reg, uint16_t value)
{
    write_reg(reg, (uint8_t)value);
    write_reg(reg+1, (uint8_t)(value >> 8));
}
static void burst(bool receive, uint16_t offset, uint8_t *buf, unsigned len)
{
    const uint8_t hdr[4] = {receive ? ETH_RX_BURST : ETH_TX_BURST,
                            (uint8_t)(offset>>8), (uint8_t)offset, 0};
    select_spi();
    spi_write_blocking(spi1,hdr,receive ? 4 : 3);
    if (receive) spi_read_blocking(spi1,0,buf,len);
    else spi_write_blocking(spi1,buf,len);
    deselect_spi();
}
static void address_changed(struct netif *n)
{
    char ip[16], mask[16], gw[16];
    ip4addr_ntoa_r(netif_ip4_addr(n), ip, sizeof ip);
    ip4addr_ntoa_r(netif_ip4_netmask(n), mask, sizeof mask);
    ip4addr_ntoa_r(netif_ip4_gw(n), gw, sizeof gw);
    log_line("[ETH] IPv4 %s mask %s gateway %s",ip,mask,gw);
}
static err_t link_output(struct netif *n, struct pbuf *p)
{
    (void)n;
    if (!speed || txused == TX_SLOTS || p->tot_len < 14 || p->tot_len > ETH_FRAME_MAX) {
        tx_drops++;
        return ERR_MEM;
    }
    if (pbuf_copy_partial(p,txbuf[txtail],p->tot_len,0) != p->tot_len) {
        tx_drops++;
        return ERR_BUF;
    }
    txlen[txtail] = p->tot_len;
    txtail = (txtail+1) % TX_SLOTS; txused++;
    return ERR_OK;
}
static err_t init_netif(struct netif *n)
{
    n->name[0]='e'; n->name[1]='n';
    n->hwaddr_len=6;
    // SDK 2.2.0 deliberately returns an all-EE flash ID in no_flash
    // builds. Do not read/erase flash merely to derive a MAC address.
    const uint8_t mac[6]={0x02,0x4b,0x52,0x4f,0x42,RETRO_ETH_MAC_SUFFIX};
    memcpy(n->hwaddr,mac,sizeof mac);
    n->mtu=1500;
    n->flags=NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;
    n->output=etharp_output; n->linkoutput=link_output;
    netif_set_hostname(n,"apple-iie");
    return ERR_OK;
}
static void set_speed(unsigned new_speed)
{
    if (new_speed == speed) return;
    if (speed) {
        speed=0;
        if (signature_ok) write_reg(ETH_ENABLE,0);
        if (dhcp_running) dhcp_stop(&netif);
        dhcp_running=false;
        netif_set_link_down(&netif);
        const ip4_addr_t zero = {0};
        netif_set_addr(&netif,&zero,&zero,&zero);
        txoff=0; txhead=0; txtail=0; txused=0;
        rxoff=0; rxlen=0;
        log_line("[ETH] link down");
    }
    if (new_speed) {
        // Discard frames queued under the old link before allowing traffic.
        for (unsigned i=0; i<2 && (read_reg(ETH_STATUS)&ETH_RX_READY); i++)
            write_reg(ETH_RX_POP,1);
        write_reg(ETH_ENABLE,1);
        speed=new_speed;
        netif_set_link_up(&netif);
        log_line("[ETH] link %u Mb/s full duplex",speed);
        err_t err=dhcp_start(&netif);
        dhcp_running=(err==ERR_OK);
        log_line("[ETH] DHCP %s (%d)",dhcp_running?"started":"failed",(int)err);
    }
}
static void phy_retry(uint64_t now)
{
    set_speed(0);
    mdio_pending=false;
    phy_state=WAIT_PHY;
    phy_reported=false;
    next_phy=now+1000000u;
}
static void phy_step(uint64_t now, uint8_t status)
{
    if (now<next_phy) return;
    if (phy_state==WAIT_PHY) {
        if (!(status&ETH_PHY_READY)) { next_phy=now+100000u; return; }
        phy_state=ID1;
    }
    uint8_t reg=0; uint16_t value=0; bool read=true;
    switch (phy_state) {
        case ID1: reg=PHY_ID1; break;
        case ID2: reg=PHY_ID2; break;
        case ADV: reg=PHY_ANAR; value=PHY_ADVERTISE_10_100_FULL; read=false; break;
        case ADV_READ: reg=PHY_ANAR; break;
        case GIG_READ: reg=PHY_GBCR; break;
        case GIG: reg=PHY_GBCR; value=0; read=false; break;
        case RESTART: reg=PHY_BMCR; value=PHY_RESTART_AN; read=false; break;
        case BMSR_FIRST: case BMSR_SECOND: reg=PHY_BMSR; break;
        case PHYSR: reg=PHY_PHYSR; break;
        default: return;
    }
    if (!mdio_pending) {
        if (status&ETH_MDIO_BUSY) {
            // Recover from a bridge reset or a stale transaction without waiting.
            next_phy=now+100000u; return;
        }
        write_reg(ETH_MDIO_REG,reg);
        if (!read) write16(ETH_MDIO_W_LO,value);
        write_reg(ETH_MDIO_CMD,read?ETH_MDIO_READ:ETH_MDIO_WRITE);
        mdio_pending=true; mdio_deadline=now+5000u;
        return;
    }
    if (status&ETH_MDIO_BUSY) {
        if (now<mdio_deadline) return;
        mdio_fail++; log_line("[ETH] MDIO timeout reg %u",(unsigned)reg); phy_retry(now); return;
    }
    mdio_pending=false;
    if (status&ETH_MDIO_ERROR) {
        mdio_fail++; log_line("[ETH] MDIO no response reg %u",(unsigned)reg); phy_retry(now); return;
    }
    if (read) value=read16(ETH_MDIO_R_LO);
    switch (phy_state) {
        case ID1: phy_id1=value; phy_state=ID2; break;
        case ID2:
            log_line("[ETH] PHY ID %04x:%04x",(unsigned)phy_id1,(unsigned)value);
            if (!eth_phy_id_ok(phy_id1,value)) {
                log_line("[ETH] unexpected PHY; MAC disabled"); phy_retry(now);
            } else phy_state=ADV;
            break;
        case ADV: phy_state=ADV_READ; break;
        case ADV_READ:
            if ((value & 0x01ff)!=PHY_ADVERTISE_10_100_FULL) {
                log_line("[ETH] ANAR readback mismatch %04x",(unsigned)value);
                phy_retry(now);
            } else phy_state=GIG;
            break;
        case GIG: phy_state=GIG_READ; break;
        case GIG_READ:
            if (value & 0x0300) {
                log_line("[ETH] gigabit advertisement still enabled %04x",(unsigned)value);
                phy_retry(now);
            } else phy_state=RESTART;
            break;
        case RESTART:
            log_line("[ETH] autonegotiation: 10/100 full duplex only");
            phy_state=BMSR_FIRST; next_phy=now+250000u; break;
        case BMSR_FIRST: phy_state=BMSR_SECOND; break;
        case BMSR_SECOND: bmsr=value; phy_state=PHYSR; break;
        case PHYSR:
            if (!phy_reported || bmsr != last_bmsr || value != last_physr) {
                log_line("[ETH] BMSR=%04x PHYSR=%04x",(unsigned)bmsr,(unsigned)value);
                phy_reported=true; last_bmsr=bmsr; last_physr=value;
            }
            set_speed(eth_phy_speed(bmsr,value));
            phy_state=BMSR_FIRST; next_phy=now+250000u;
            break;
        default: break;
    }
}

static void receive_step(void)
{
    if (!rxlen) {
        rxlen=read16(ETH_RX_LEN_LO);
        if (rxlen<14 || rxlen>ETH_FRAME_MAX) {
            rx_drops++; write_reg(ETH_RX_POP,1); rxlen=0; return;
        }
        rxoff=0;
    }
    unsigned len=rxlen-rxoff;
    if (len>ETH_BURST_MAX) len=ETH_BURST_MAX;
    burst(true,rxoff,rxbuf+rxoff,len); rxoff+=len;
    if (rxoff!=rxlen) return;
    write_reg(ETH_RX_POP,1);
    rx_frames++;
    // Only broadcast or our unicast; first drop has no multicast services.
    static const uint8_t broadcast[6]={255,255,255,255,255,255};
    if (!memcmp(rxbuf,netif.hwaddr,6) || !memcmp(rxbuf,broadcast,6)) {
        struct pbuf *p=pbuf_alloc(PBUF_RAW,rxlen,PBUF_POOL);
        if (!p) rx_drops++;
        else if (pbuf_take(p,rxbuf,rxlen)!=ERR_OK || netif.input(p,&netif)!=ERR_OK) {
            pbuf_free(p); rx_drops++;
        }
    }
    rxlen=0; rxoff=0;
}
static void transmit_step(void)
{
    if (!txoff) {
        write_reg(ETH_TX_CMD,ETH_TX_BEGIN);
        write16(ETH_TX_LEN_LO,txlen[txhead]);
    }
    unsigned len=txlen[txhead]-txoff;
    if (len>ETH_BURST_MAX) len=ETH_BURST_MAX;
    burst(false,txoff,txbuf[txhead]+txoff,len); txoff+=len;
    if (txoff!=txlen[txhead]) return;
    write_reg(ETH_TX_CMD,ETH_TX_COMMIT);
    if (read_reg(ETH_STATUS)&ETH_TX_INVALID) tx_drops++;
    else tx_frames++;
    txhead=(txhead+1)%TX_SLOTS; txused--; txoff=0;
}

void ethernet_init(void)
{
    gpio_init(SPI_CS); gpio_put(SPI_CS,1); gpio_set_dir(SPI_CS,GPIO_OUT);
    spi_init(spi1,SPI_HZ);
    spi_set_format(spi1,8,SPI_CPOL_0,SPI_CPHA_0,SPI_MSB_FIRST);
    gpio_set_function(SPI_RX,GPIO_FUNC_SPI);
    gpio_set_function(SPI_SCK,GPIO_FUNC_SPI);
    gpio_set_function(SPI_TX,GPIO_FUNC_SPI);
    uart_init(uart0,UART_BAUD);
    gpio_set_function(UART_TX,GPIO_FUNC_UART);
    // GPIO17 remains untouched (UART RX is not needed).
    lwip_init();
    const ip4_addr_t zero={0};
    if (!netif_add(&netif,&zero,&zero,&zero,NULL,init_netif,ethernet_input)) {
        log_line("[ETH] netif initialization failed"); return;
    }
    netif_set_default(&netif);
    netif_set_status_callback(&netif,address_changed);
    netif_set_up(&netif);
    log_line("[ETH] SPI1 %lu Hz, MAC %02x:%02x:%02x:%02x:%02x:%02x",
             (unsigned long)spi_get_baudrate(spi1),(unsigned)netif.hwaddr[0],(unsigned)netif.hwaddr[1],
             (unsigned)netif.hwaddr[2],(unsigned)netif.hwaddr[3],(unsigned)netif.hwaddr[4],(unsigned)netif.hwaddr[5]);
    started=true;
}
static void ethernet_bridge_task(uint64_t now)
{
    drain_log();
    if (!started) return;
    if (now>=next_signature) {
        bool ok=read_reg(ETH_ID)==ETH_SIGNATURE;
        if (ok!=signature_ok) {
            signature_ok=ok;
            log_line("[ETH] FPGA bridge %s",ok?"detected":"lost");
            phy_retry(now);
        } else if (!ok) log_line("[ETH] waiting for FPGA bridge ID e1");
        next_signature=now+1000000u;
    }
    sys_check_timeouts();
    if (!signature_ok) return;
    const uint8_t status=read_reg(ETH_STATUS);
    if (status==0xff) return;
    if (speed && !(status&ETH_MAC_ENABLED)) {
        // The FPGA could have been reset independently between probes.
        phy_retry(now); return;
    }
    phy_step(now,status);
    if (speed && !dhcp_running && now>=next_report) dhcp_running=dhcp_start(&netif)==ERR_OK;
    if (speed && (status&ETH_MAC_ENABLED)) {
        const bool rx=(status&ETH_RX_READY)!=0, tx=txused && !(status&ETH_TX_BUSY);
        if (rx && (!tx || prefer_rx)) { receive_step(); prefer_rx=false; }
        else if (tx) { transmit_step(); prefer_rx=true; }
    }
    #ifdef ETHERNET_PERIODIC_REPORT
    if (now>=next_report) {
        log_line("[ETH] rx=%lu drop=%lu bad8=%u full8=%u tx=%lu drop=%lu mdioerr=%lu",
                 (unsigned long)rx_frames,(unsigned long)rx_drops,read_reg(ETH_RX_BAD),
                 read_reg(ETH_RX_FULL),(unsigned long)tx_frames,(unsigned long)tx_drops,
                 (unsigned long)mdio_fail);
        next_report=now+5000000u;
    }
    #endif
}


// Keep the Telnet task independent of the bounded SPI1 work, including on
// link failure. It never accesses the Apple IOMEM SPI bus directly.
void ethernet_task(uint64_t now, firmware_app_t *app)
{
    network_time_tick(now);
    ethernet_bridge_task(now);
    if (!started) return;
    const bool available=speed && signature_ok &&
                         !ip4_addr_isany_val(*netif_ip4_addr(&netif));
    network_time_task(available,netif_ip4_addr(&netif));
    console_context_t ctx={
        .app=app, .now=now, .speed=speed, .rx_frames=rx_frames,
        .rx_drops=rx_drops, .tx_frames=tx_frames, .tx_drops=tx_drops,
        .mdio_fail=mdio_fail,
    };
    ip4addr_ntoa_r(netif_ip4_addr(&netif),ctx.ip,sizeof ctx.ip);
    ip4addr_ntoa_r(netif_ip4_netmask(&netif),ctx.mask,sizeof ctx.mask);
    ip4addr_ntoa_r(netif_ip4_gw(&netif),ctx.gateway,sizeof ctx.gateway);
    memcpy(ctx.mac,netif.hwaddr,sizeof ctx.mac);
    network_time_status(ctx.network_time,sizeof ctx.network_time);
    telnet_server_task(&ctx,available);
}
