#include "spi_bitbang.h"

static void drive(const spi_bitbang_t *bus, spi_pin_t pin, bool level)
{
    bus->ops->drive(bus->ctx, pin, level);
}

static void delay(const spi_bitbang_t *bus, uint32_t ns)
{
    bus->ops->delay_ns(bus->ctx, ns);
}

static void clock_high_then_low(const spi_bitbang_t *bus)
{
    drive(bus, SPI_PIN_SCK, true);
    delay(bus, bus->half_period_ns);
    drive(bus, SPI_PIN_SCK, false);
}

static void idle(const spi_bitbang_t *bus)
{
    drive(bus, SPI_PIN_SCK, false);
    drive(bus, SPI_PIN_MOSI, false);
    drive(bus, SPI_PIN_CS, true);
}

bool spi_bitbang_exchange(void *ctx, uint16_t tx, uint16_t *rx)
{
    const spi_bitbang_t *bus = ctx;
    const uint32_t half = bus->half_period_ns;
    const uint32_t tick = half / 2;
    idle(bus);
    if (half < SPI_DEFAULT_HALF_PERIOD_NS || half % 2)
        return false;

    delay(bus, half);
    for (unsigned i = 0; i < 5; ++i) {
        clock_high_then_low(bus);
        delay(bus, half);
    }
    drive(bus, SPI_PIN_CS, false);
    delay(bus, half);

    uint16_t word = 0;
    bool ok = true;
    for (uint16_t mask = 1u << (SPI_WORD_BITS - 1); mask; mask >>= 1) {
        bool level;
        drive(bus, SPI_PIN_MOSI, (tx & mask) != 0);
        delay(bus, tick);
        if (!bus->ops->sample_miso(bus->ctx, &level)) {
            ok = false;
            break;
        }
        word = (uint16_t)((word << 1) | (unsigned)level);
        delay(bus, tick);
        clock_high_then_low(bus);
    }
    if (ok) {
        // A tolerated legacy clock, not a fourteenth response bit.
        drive(bus, SPI_PIN_MOSI, false);
        delay(bus, half);
        clock_high_then_low(bus);
        *rx = word;
    }

    delay(bus, half);
    idle(bus);
    delay(bus, half);
    return ok;
}