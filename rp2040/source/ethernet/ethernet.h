#ifndef RETRO_ETHERNET_H
#define RETRO_ETHERNET_H
#include "app.h"
void ethernet_init(void);
void ethernet_task(uint64_t now, firmware_app_t *app);
#endif
