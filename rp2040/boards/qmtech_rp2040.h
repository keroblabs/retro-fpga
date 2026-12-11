#ifndef RETRO_BOARD_QMTECH_RP2040_H
#define RETRO_BOARD_QMTECH_RP2040_H

pico_board_cmake_set(PICO_PLATFORM, rp2040)

#define RETRO_QMTECH_RP2040 1
#define PICO_DEFAULT_LED_PIN 25

// Physical SWD flash probe: W25Q64, not the W25Q16 shown in the schematic.
pico_board_cmake_set_default(PICO_FLASH_SIZE_BYTES, (8 * 1024 * 1024))
#ifndef PICO_FLASH_SIZE_BYTES
#define PICO_FLASH_SIZE_BYTES (8 * 1024 * 1024)
#endif

// No default UART/SPI/I2C pins: daughterboard routes these to FPGA or JTAG.
// Keep SDK support for early RP2040 silicon.
#ifndef PICO_RP2040_B0_SUPPORTED
#define PICO_RP2040_B0_SUPPORTED 1
#endif

#endif
