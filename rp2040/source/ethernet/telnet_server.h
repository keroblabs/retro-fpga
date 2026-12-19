#ifndef RETRO_ETH_TELNET_SERVER_H
#define RETRO_ETH_TELNET_SERVER_H
#include "console.h"

// Core 0 only; call after lwip_init and on every Ethernet scheduler pass.
void telnet_server_task(const console_context_t *ctx, bool available);
#endif
