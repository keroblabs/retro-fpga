#ifndef RETRO_RP2040_BOARD_H
#define RETRO_RP2040_BOARD_H

#include "spi_bitbang.h"

void board_init(void);
spi_bus_t board_spi(void);
bool board_uart_read(void *ctx, uint8_t *data, uint8_t *errors);
void board_led(bool on);

#endif