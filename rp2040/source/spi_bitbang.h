#ifndef RETRO_RP2040_SPI_BITBANG_H
#define RETRO_RP2040_SPI_BITBANG_H

#include <stdbool.h>
#include <stdint.h>

typedef enum { SPI_PIN_CS, SPI_PIN_SCK, SPI_PIN_MOSI } spi_pin_t;

typedef struct {
    void (*drive)(void *ctx, spi_pin_t pin, bool level);
    bool (*sample_miso)(void *ctx, bool *level);
    void (*delay_us)(void *ctx, uint32_t us);
} spi_gpio_ops_t;

typedef struct {
    const spi_gpio_ops_t *ops;
    void *ctx;
    uint32_t half_period_us;
} spi_bus_t;

typedef struct { uint8_t flags, data; } spi_reply_t;

void spi_bitbang_idle(const spi_bus_t *bus);
// Failure leaves the pins idle, but does not prove that the slave did not commit.
bool spi_bitbang_frame(const spi_bus_t *bus, uint8_t selector, uint8_t data,
                       spi_reply_t *reply);

#endif