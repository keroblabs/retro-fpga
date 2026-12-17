#ifndef RETRO_TEST_SPI_BITBANG_H
#define RETRO_TEST_SPI_BITBANG_H

#include "spi_link.h"

enum { SPI_DEFAULT_HALF_PERIOD_NS = 250 };

typedef enum { SPI_PIN_CS, SPI_PIN_SCK, SPI_PIN_MOSI } spi_pin_t;

typedef struct {
    void (*drive)(void *ctx, spi_pin_t pin, bool level);
    bool (*sample_miso)(void *ctx, bool *level);
    void (*delay_ns)(void *ctx, uint32_t ns);
} spi_gpio_ops_t;

// Test-only wire model of fpga_spi.pio; no Pico SDK needed for host tests.
typedef struct {
    const spi_gpio_ops_t *ops;
    void *ctx;
    uint32_t half_period_ns;
} spi_bitbang_t;

bool spi_bitbang_exchange(void *ctx, uint16_t tx, uint16_t *rx);

#endif