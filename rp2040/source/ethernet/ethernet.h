#ifndef RETRO_ETHERNET_H
#define RETRO_ETHERNET_H
#include <stdint.h>
void ethernet_init(void);
void ethernet_task(uint64_t now);
#endif
