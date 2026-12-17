#ifndef RETRO_BOARD_QMTECH_RP2040_H
#define RETRO_BOARD_QMTECH_RP2040_H

pico_board_cmake_set(PICO_PLATFORM, rp2040)

#define RETRO_QMTECH_RP2040 1
#define PICO_DEFAULT_LED_PIN 25

#define RETRO_FPGA_RESET_N_PIN 3 // J2_IO43 / U6 pin 43 / FPGA R9
#define RETRO_SPI_MISO_PIN 4
#define RETRO_SPI_CS_PIN 5
#define RETRO_SPI_SCK_PIN 6
#define RETRO_SPI_MOSI_PIN 7
// Daughterboard J1 TDO; receive only, with the JTAG link isolated.
// RP2040's UART mux on GPIO18 is UART0 CTS, not RX.
#define RETRO_KEYBOARD_RX_PIN 18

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
