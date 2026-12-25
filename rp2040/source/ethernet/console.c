#include "console.h"
#include <stdio.h>
#include <string.h>

enum { DATA, IAC, OPTION, SUBNEG, SUBNEG_IAC, ESCAPE, CSI };
enum { TEL_SE=240, TEL_SB=250, TEL_WILL=251, TEL_WONT=252,
       TEL_DO=253, TEL_DONT=254, TEL_IAC=255 };
#define PROMPT "apple> "

static void output(console_t *c, const char *s)
{
    c->output_len = strlen(s);
    if (c->output_len >= sizeof c->output)
        c->output_len = sizeof c->output-1;
    memcpy(c->output,s,c->output_len);
    c->output_off = 0;
}

void console_init(console_t *c)
{
    *c = (console_t){0};
    output(c,"Kerob Labs Apple IIe\r\n"
             "Remote management console (trusted LAN only)\r\n"
             "Type help for commands.\r\n" PROMPT);
}

static unsigned le16(const uint8_t *p)
{
    return (unsigned)p[0] | (unsigned)p[1]<<8;
}

static unsigned long le32(const uint8_t *p)
{
    return (unsigned long)le16(p) | (unsigned long)le16(p+2)<<16;
}

static void print_cpu_debug(console_t *c, const uint8_t *d)
{
    size_t n=0;
    // 208 rows at most. Bound every append even if the wire is corrupt.
#define APPEND(...) do { \
    int len=snprintf((char *)c->output+n,sizeof c->output-n,__VA_ARGS__); \
    if (len<0 || (size_t)len>=sizeof c->output-n) { \
        output(c,"ERR: CPU debug output too long\r\n" PROMPT); return; \
    } n+=(size_t)len; \
} while (0)
    APPEND("CPU address: $%02X%04X last opcode: $%04X=$%02X\r\n"
           "IRQ asserted: %u bus error: %u ready: %u halted: %u boot: %u valid: %u RW: %u\r\n"
           "CPU bus cycles: %lu IRQ edges: %u vector pulls: %u\r\n"
           "Last vector: $%04X -> $%04X MMU: $%02X\r\n",
           (unsigned)d[4],le16(d+2),le16(d+5),(unsigned)d[7],
           (unsigned)(d[1]&1),(unsigned)((d[1]>>1)&1),
           (unsigned)((d[1]>>2)&1),(unsigned)((d[1]>>3)&1),
           (unsigned)((d[1]>>5)&1),(unsigned)((d[1]>>6)&1),
           (unsigned)((d[1]>>7)&1),le32(d+8),le16(d+12),le16(d+18),
           le16(d+14),le16(d+16),(unsigned)d[22]);
    for (unsigned group=0;group<2;++group) {
        const unsigned count=d[20+group], max=group?CPU_DEBUG_RECENT_ENTRIES:CPU_DEBUG_IRQ_ENTRIES;
        const unsigned base=group?CPU_DEBUG_RECENT_OFFSET:32;
        APPEND("%s (%u):\r\n",group?"Recent bus":"First bus after latest IRQ",count);
        for (unsigned i=0;i<count && i<max;++i) {
            const uint8_t *r=d+base+4*i;
            const unsigned f=r[3];
            APPEND("%02u $%04X %c $%02X I%u A%u L%u\r\n",i,le16(r),
                   f&4?'V':f&2?'F':f&1?'R':'W',(unsigned)r[2],
                   (f>>3)&1,(f>>4)&1,(f>>5)&1);
        }
    }
    APPEND("V=vector F=opcode R=read W=write I=IRQ A=ALTZP L=LC read\r\n" PROMPT);
    c->output_len=n; c->output_off=0;
#undef APPEND
}

static void execute(console_t *c, const console_context_t *ctx)
{
    c->line[c->line_len]=0;
    char *word=c->line;
    while (*word==' ' || *word=='\t') word++;
    char *end=word+strlen(word);
    while (end>word && (end[-1]==' ' || end[-1]=='\t')) *--end=0;
    if (c->overflow) {
        output(c,"ERR: line too long\r\n" PROMPT);
    } else if (!*word) {
        output(c,PROMPT);
    } else if (!strcmp(word,"help")) {
        output(c,"help     List commands\r\n"
                 "status   Apple service and Ethernet status\r\n"
                 "version  Firmware console revision\r\n"
                 "uptime   RP2040 uptime\r\n"
                 "mouse    Mouse IRQ and mailbox diagnostics\r\n"
                 "cpu      Passive FPGA CPU/vector/bus trace\r\n"
                 "mouseirq on|off|once  Diagnostic IRQ wire override\r\n"
                 "reset    Plain Apple CPU reset\r\n"
                 "quit     Close this session\r\n" PROMPT);
    } else if (!strcmp(word,"version")) {
        output(c,"Kerob Labs Apple IIe RP2040 console v1 (E5/E6)\r\n" PROMPT);
    } else if (!strcmp(word,"uptime")) {
        // Avoid 64-bit printf on the SRAM-only Arm target.
        const uint64_t secs=ctx->now/1000000u;
        snprintf((char *)c->output,sizeof c->output,
                 "%lu days %02u:%02u:%02u\r\n" PROMPT,
                 (unsigned long)(secs/86400u),(unsigned)(secs/3600u%24u),
                 (unsigned)(secs/60u%60u),(unsigned)(secs%60u));
        c->output_len=strlen((char *)c->output); c->output_off=0;
    } else if (!strcmp(word,"status")) {
        const firmware_app_t *a=ctx->app;
        snprintf((char *)c->output,sizeof c->output,
                 "Apple service: %s (fault %u)\r\n"
                 "ROM download: %lu bytes, %lu attempt(s)\r\n"
                 "Ethernet: %u Mb/s%s\r\n"
                 "MAC: %02x:%02x:%02x:%02x:%02x:%02x\r\n"
                 "IPv4: %s mask %s gateway %s\r\n"
                 "RX: %lu accepted, %lu dropped\r\n"
                 "TX: %lu committed, %lu dropped\r\n"
                 "MDIO errors: %lu\r\n"
                 "Network time: %s\r\n" PROMPT,
                 a->diag.stage==APP_DOWNLOAD_COMPLETE?"ROM loaded":
                 a->diag.stage==APP_FAULT?"fault":"booting",(unsigned)a->diag.fault,
                 (unsigned long)a->diag.boot_bytes_consumed,(unsigned long)a->diag.boot_attempts,
                 ctx->speed,ctx->speed?" full duplex":" (down)",
                 (unsigned)ctx->mac[0],(unsigned)ctx->mac[1],(unsigned)ctx->mac[2],
                 (unsigned)ctx->mac[3],(unsigned)ctx->mac[4],(unsigned)ctx->mac[5],
                 ctx->ip,ctx->mask,ctx->gateway,
                 (unsigned long)ctx->rx_frames,(unsigned long)ctx->rx_drops,
                 (unsigned long)ctx->tx_frames,(unsigned long)ctx->tx_drops,
                 (unsigned long)ctx->mdio_fail,
                 ctx->network_time[0]?ctx->network_time:"not synchronized");
        c->output_len=strlen((char *)c->output); c->output_off=0;
    } else if (!strcmp(word,"mouse")) {
        const iomem_t *io=&ctx->app->iomem;
        snprintf((char *)c->output,sizeof c->output,
                 "Mouse mode: $%02X pending: $%02X last SERVE: $%02X\r\n"
                 "IRQ sent: %u inhibit: %u once: %u assert/release: %lu/%lu\r\n"
                 "VBL counter: %u valid: %u edges: %lu\r\n"
                 "INIT: %lu SET: %lu CLAMP: %lu SERVE: %lu READ: %lu\r\n"
                 "CLEAR: %lu POS: %lu HOME: %lu COUT: %lu CIN: %lu\r\n"
                 "XY: %u,%u button: %u\r\n"
                 "IOMEM phase: %u command: $%02X commands: %lu RX/TX: %lu/%lu\r\n" PROMPT,
                 (unsigned)io->mouse.mode,(unsigned)io->mouse.irq,(unsigned)io->last_mouse_serve,
                 (unsigned)io->sent_mouse_irq,(unsigned)io->mouse_irq_inhibit,(unsigned)io->mouse_irq_once,
                 (unsigned long)io->mouse_irq_asserts,(unsigned long)io->mouse_irq_releases,
                 (unsigned)io->vbl_count,(unsigned)io->vbl_valid,(unsigned long)io->mouse_vbl_edges,
                 (unsigned long)io->mouse_calls[MOUSE_INIT],(unsigned long)io->mouse_calls[MOUSE_SET],
                 (unsigned long)io->mouse_calls[MOUSE_CLAMP],(unsigned long)io->mouse_calls[MOUSE_SERVE],
                 (unsigned long)io->mouse_calls[MOUSE_READ],(unsigned long)io->mouse_calls[MOUSE_CLEAR],
                 (unsigned long)io->mouse_calls[MOUSE_POS],(unsigned long)io->mouse_calls[MOUSE_HOME],
                 (unsigned long)io->mouse_calls[MOUSE_COUT],(unsigned long)io->mouse_calls[MOUSE_CIN],
                 (unsigned)io->mouse.x,(unsigned)io->mouse.y,(unsigned)io->mouse.button,
                 (unsigned)io->phase,(unsigned)io->command,(unsigned long)io->commands,
                 (unsigned long)io->consumed,(unsigned long)io->accepted);
        c->output_len=strlen((char *)c->output); c->output_off=0;
    } else if (!strcmp(word,"mouseirq once")) {
        ctx->app->iomem.mouse_irq_once=true;
        ctx->app->iomem.mouse_irq_inhibit=false;
        output(c,"Mouse IRQ armed for one service (then inhibited)\r\n" PROMPT);
    } else if (!strcmp(word,"mouseirq off") || !strcmp(word,"mouseirq on")) {
        // The cooperative IOMEM owner publishes the level, never Telnet.
        // Preserve the card mode and pending causes for diagnosis.
        ctx->app->iomem.mouse_irq_once=false;
        ctx->app->iomem.mouse_irq_inhibit=!strcmp(word,"mouseirq off");
        output(c,ctx->app->iomem.mouse_irq_inhibit?
            "Mouse IRQ inhibited (pending causes retained; check mouse)\r\n" PROMPT:
            "Mouse IRQ enabled (check mouse)\r\n" PROMPT);
    } else if (!strcmp(word,"cpu")) {
        if (app_request_cpu_debug(ctx->app,ctx->now)) {
            c->waiting_cpu_debug=true;
            output(c,"Reading FPGA CPU snapshot...\r\n");
        } else output(c,"ERR: CPU snapshot unavailable\r\n" PROMPT);
    } else if (!strcmp(word,"reset")) {
        if (app_request_cpu_reset(ctx->app,ctx->now)) {
            c->waiting_reset=true;
            output(c,"CPU reset requested...\r\n");
        } else {
            output(c,"ERR: CPU reset unavailable (boot, fault, buttons or reset busy)\r\n" PROMPT);
        }
    } else if (!strcmp(word,"quit")) {
        c->closing=true;
        output(c,"Bye.\r\n");
    } else {
        output(c,"ERR: unknown command; type help\r\n" PROMPT);
    }
    c->line_len=0;
    c->overflow=false;
}

void console_poll(console_t *c, const console_context_t *ctx)
{
    if (c->output_off!=c->output_len) return;
    if (c->waiting_cpu_debug) {
        if (ctx->app->cpu_debug==APP_CPU_DEBUG_DONE)
            print_cpu_debug(c,ctx->app->cpu_debug_data);
        else if (ctx->app->cpu_debug==APP_CPU_DEBUG_FAILED)
            output(c,"ERR: CPU snapshot unavailable (unsupported FPGA, reset, link or timeout)\r\n" PROMPT);
        else return;
        c->waiting_cpu_debug=false;
        return;
    }
    if (!c->waiting_reset) return;
    if (ctx->app->remote_reset==APP_REMOTE_RESET_DONE) {
        // The SPI response and guard are observable; CPU execution is not.
        output(c,"CPU reset issued; guard elapsed; IOMEM responding.\r\n" PROMPT);
    } else if (ctx->app->remote_reset==APP_REMOTE_RESET_FAILED) {
        output(c,"ERR: CPU reset failed or timed out\r\n" PROMPT);
    } else return;
    c->waiting_reset=false;
}

void console_feed(console_t *c, uint8_t b, const console_context_t *ctx)
{
    if (c->output_off!=c->output_len || c->waiting_reset || c->waiting_cpu_debug || c->closing) return;
    // NVT Telnet: reject all options (client local echo), consume subnegotiation,
    // and handle escaped IAC. Parser state survives TCP segment boundaries.
    switch (c->telnet_state) {
    case IAC:
        if (b==TEL_DO || b==TEL_DONT || b==TEL_WILL || b==TEL_WONT) {
            c->telnet_verb=b; c->telnet_state=OPTION;
        } else if (b==TEL_SB) c->telnet_state=SUBNEG;
        else c->telnet_state=DATA;
        return;
    case OPTION:
        if (c->telnet_verb==TEL_DO || c->telnet_verb==TEL_WILL) {
            c->output[0]=TEL_IAC;
            c->output[1]=c->telnet_verb==TEL_DO?TEL_WONT:TEL_DONT;
            c->output[2]=b; c->output_len=3; c->output_off=0;
        }
        c->telnet_state=DATA;
        return;
    case SUBNEG:
        if (b==TEL_IAC) c->telnet_state=SUBNEG_IAC;
        return;
    case SUBNEG_IAC:
        c->telnet_state=b==TEL_SE?DATA:SUBNEG;
        return;
    default: break;
    }
    if (b==TEL_IAC) { c->telnet_state=IAC; return; }
    if (c->telnet_state==ESCAPE) {
        c->telnet_state=b=='[' || b=='O'?CSI:DATA; return;
    }
    if (c->telnet_state==CSI) {
        if (b>=0x40 && b<=0x7e) c->telnet_state=DATA;
        return;
    }
    if (c->skip_lf) {
        c->skip_lf=false;
        if (b=='\n' || b==0) return;
    }
    if (b==0x1b) { c->telnet_state=ESCAPE; return; }
    if (b=='\r' || b=='\n') {
        c->skip_lf=b=='\r';
        execute(c,ctx);
    } else if (b==8 || b==127) {
        if (c->line_len && !c->overflow) c->line_len--;
    } else if (b=='\t' || (b>=32 && b<=126)) {
        if (c->line_len<sizeof c->line-1) c->line[c->line_len++]=(char)b;
        else c->overflow=true; // Reject whole line, never execute a truncated command.
    }
}
