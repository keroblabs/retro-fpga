#ifndef RETRO_RP2040_SPI_LINK_H
#define RETRO_RP2040_SPI_LINK_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    // Exchange one right-aligned wire word. Return with CS high, SCK/MOSI
    // low even on failure. Failure does not imply the slave did not commit.
    bool (*exchange)(void *ctx, uint16_t tx, uint16_t *rx);
    void *ctx;
} spi_bus_t;

typedef struct { uint8_t flags, data; } spi_reply_t;

enum { SPI_SELECTOR_MASK = 0x1f, SPI_WORD_BITS = 13 };

static inline bool spi_frame(const spi_bus_t *bus, uint8_t selector, uint8_t data,
                             spi_reply_t *reply)
{
    uint16_t rx;
    if (selector > SPI_SELECTOR_MASK ||
        !bus->exchange(bus->ctx, ((uint16_t)selector << 8) | data, &rx))
        return false;
    reply->flags = (uint8_t)(rx >> 8);
    reply->data = (uint8_t)rx;
    return true;
}

#endif