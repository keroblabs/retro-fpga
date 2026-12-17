#ifndef RETRO_RP2040_BOARD_H
#define RETRO_RP2040_BOARD_H

#include "spi_link.h"

// Assert FPGA reset and prepare the board with the SPI bus idle.
void board_init(void);
// Release FPGA reset after application initialization; wait before polling.
void board_start_fpga(void);
spi_bus_t board_spi(void);
bool board_uart_read(void *ctx, uint8_t *data, uint8_t *errors);
void board_led(bool on);

#endif