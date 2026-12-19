#ifndef RETRO_NETWORK_TIME_H
#define RETRO_NETWORK_TIME_H
#include "network_clock.h"
#include "lwip/ip4_addr.h"

// Core 0 only. Must be called before input processing, and task after it.
// The clock remains readable in holdover even if Ethernet goes down.
void network_time_tick(uint64_t now_us);
void network_time_task(bool available, const ip4_addr_t *local);
bool network_time_read(uint64_t now_us, uint64_t *unix_us);
void network_time_status(char *out, size_t size);
#endif
