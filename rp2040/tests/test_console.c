#include "console.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"%d: %s\n",__LINE__,#x); exit(1); } } while (0)

static console_t c;
static firmware_app_t app;
static console_context_t ctx={.app=&app,.now=UINT64_C(90061000000),
    .speed=100,.ip="192.168.0.42",.mask="255.255.255.0",.gateway="192.168.0.1"};

static void expect(const char *s)
{
    CHECK(c.output_len>c.output_off);
    char msg[CONSOLE_OUTPUT_SIZE+1];
    memcpy(msg,c.output,c.output_len);
    msg[c.output_len]=0;
    CHECK(strstr(msg,s)!=NULL);
    c.output_off=c.output_len;
}
static void feed(const char *s)
{
    while (*s) console_feed(&c,(uint8_t)*s++,&ctx);
}
int main(void)
{
    app.diag.stage=APP_DOWNLOAD_COMPLETE;
    console_init(&c);
    expect("apple> ");
    // Fragmented Telnet negotiation (WILL -> DONT), escaped IAC in SB.
    const uint8_t neg[]={255,251,31};
    for (unsigned i=0;i<sizeof neg;i++) console_feed(&c,neg[i],&ctx);
    CHECK(c.output_len==3 && c.output[0]==255 && c.output[1]==254 && c.output[2]==31);
    c.output_off=c.output_len;
    const uint8_t sub[]={255,250,31,1,255,255,2,255,240};
    for (unsigned i=0;i<sizeof sub;i++) console_feed(&c,sub[i],&ctx);
    feed("hel"); feed("p\r"); expect("reset");
    feed("\n"); CHECK(c.output_off==c.output_len);
    feed(" status  \r"); expect("Network time: not synchronized");
    console_feed(&c,0,&ctx); CHECK(c.output_off==c.output_len);
    snprintf(ctx.network_time,sizeof ctx.network_time,"2026-12-19 19:00:01 UTC (NTP, age 1s)");
    feed("status\n"); expect("Network time: 2026-12-19 19:00:01 UTC (NTP, age 1s)");
    feed("uptimx\b" "e\n"); expect("1 days 01:01:01");
    feed("version\n"); expect("v1");
    app.iomem.mouse.mode=15;
    app.iomem.mouse.irq=MOUSE_IRQ_VBL;
    app.iomem.mouse_calls[MOUSE_SERVE]=12;
    feed("mouse\n"); expect("Mouse mode: $0F pending: $08");
    feed("mouse\n"); expect("SERVE: 12");
    feed("mouseirq off\n"); expect("inhibited");
    CHECK(app.iomem.mouse_irq_inhibit && app.iomem.mouse.irq==MOUSE_IRQ_VBL);
    feed("mouseirq on\n"); expect("enabled");
    CHECK(!app.iomem.mouse_irq_inhibit);
    feed("mouseirq once\n"); expect("armed for one service");
    CHECK(app.iomem.mouse_irq_once && !app.iomem.mouse_irq_inhibit);
    feed("mouseirq off\n"); expect("inhibited");
    CHECK(app.iomem.mouse_irq_inhibit && !app.iomem.mouse_irq_once);
    feed("mouseirq on\n"); expect("enabled");
    feed("cpu\n"); expect("Reading FPGA CPU snapshot");
    CHECK(c.waiting_cpu_debug && app.cpu_debug==APP_CPU_DEBUG_PENDING);
    console_poll(&c,&ctx); CHECK(c.output_off==c.output_len);
    app.cpu_debug_data[0]=CPU_DEBUG_SIGNATURE;
    app.cpu_debug_data[1]=3;
    app.cpu_debug_data[14]=0xfe; app.cpu_debug_data[15]=0xff;
    app.cpu_debug_data[16]=0x04; app.cpu_debug_data[17]=0xfd;
    app.cpu_debug_data[20]=CPU_DEBUG_IRQ_ENTRIES; app.cpu_debug_data[21]=CPU_DEBUG_RECENT_ENTRIES;
    app.cpu_debug_data[32+4*(CPU_DEBUG_IRQ_ENTRIES-1)]=0xab;
    app.cpu_debug_data[CPU_DEBUG_RECENT_OFFSET]=0xcd;
    app.cpu_debug=APP_CPU_DEBUG_DONE;
    console_poll(&c,&ctx);
    CHECK(!c.waiting_cpu_debug);
    CHECK(strstr((char *)c.output,"191 $00AB")!=NULL);
    CHECK(strstr((char *)c.output,"00 $00CD")!=NULL);
    expect("Last vector: $FFFE -> $FD04");
    feed("cpu\n"); expect("Reading FPGA CPU snapshot");
    app.cpu_debug=APP_CPU_DEBUG_FAILED;
    console_poll(&c,&ctx); expect("unsupported FPGA");
    feed("notacommand\n"); expect("unknown command");
    feed("\x1b[Ahelp\n"); expect("List commands");
    for (unsigned i=0;i<CONSOLE_LINE_SIZE+10;i++) console_feed(&c,'x',&ctx);
    feed("\n"); expect("line too long");
    feed("reset extra\n"); expect("unknown command");
    CHECK(app.remote_reset==APP_REMOTE_RESET_IDLE);
    feed("reset\n"); expect("requested");
    CHECK(c.waiting_reset && app.remote_reset==APP_REMOTE_RESET_PENDING);
    console_poll(&c,&ctx); CHECK(c.output_off==c.output_len);
    app.remote_reset=APP_REMOTE_RESET_DONE;
    console_poll(&c,&ctx); expect("guard elapsed");
    CHECK(!c.waiting_reset);
    app.hid.gamepad_buttons=1;
    feed("reset\n"); expect("unavailable");
    app.hid.gamepad_buttons=0;
    feed("reset\n"); expect("requested");
    app.remote_reset=APP_REMOTE_RESET_FAILED;
    console_poll(&c,&ctx); expect("failed or timed out");
    feed("quit\n"); expect("Bye");
    CHECK(c.closing);
    console_init(&c); expect("apple> ");
    CHECK(!c.closing && !c.waiting_reset);
    puts("Console tests passed");
    return 0;
}
