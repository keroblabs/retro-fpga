#ifndef RETRO_ETH_CONSOLE_H
#define RETRO_ETH_CONSOLE_H
#include "app.h"
#include <stddef.h>

enum { CONSOLE_LINE_SIZE=80, CONSOLE_OUTPUT_SIZE=2048, CONSOLE_PORT=23 };
typedef struct {
    firmware_app_t *app;
    uint64_t now;
    unsigned speed;
    char ip[16], mask[16], gateway[16];
    char network_time[96];
    uint8_t mac[6];
    uint32_t rx_frames, rx_drops, tx_frames, tx_drops, mdio_fail;
} console_context_t;

typedef struct {
    char line[CONSOLE_LINE_SIZE];
    uint8_t output[CONSOLE_OUTPUT_SIZE];
    size_t line_len, output_len, output_off;
    uint8_t telnet_state, telnet_verb;
    bool overflow, skip_lf, waiting_reset, waiting_cpu_debug, closing;
} console_t;

// Caller owns output until copied to TCP. Do not feed another byte while
// output is pending or a reset is outstanding.
void console_init(console_t *c);
void console_feed(console_t *c, uint8_t byte, const console_context_t *ctx);
void console_poll(console_t *c, const console_context_t *ctx);
#endif
