#include "spi_bitbang.h"
#include "protocol.h"

static void drive(const spi_bus_t *bus, spi_pin_t pin, bool level)
{
    bus->ops->drive(bus->ctx, pin, level);
}

static void half_period(const spi_bus_t *bus)
{
    bus->ops->delay_us(bus->ctx, bus->half_period_us);
}

static void clock_high_then_low(const spi_bus_t *bus)
{
    drive(bus, SPI_PIN_SCK, true);
    half_period(bus);
    drive(bus, SPI_PIN_SCK, false);
}

void spi_bitbang_idle(const spi_bus_t *bus)
{
    drive(bus, SPI_PIN_SCK, false);
    drive(bus, SPI_PIN_MOSI, false);
    drive(bus, SPI_PIN_CS, true);
}

bool spi_bitbang_frame(const spi_bus_t *bus, uint8_t selector, uint8_t data,
                       spi_reply_t *reply)
{
    spi_bitbang_idle(bus);
    if (selector > 0x1f || bus->half_period_us < SPI_MIN_HALF_PERIOD_US)
        return false;

    half_period(bus);
    for (unsigned i = 0; i < 5; ++i) {
        half_period(bus);
        clock_high_then_low(bus);
    }
    half_period(bus);
    drive(bus, SPI_PIN_CS, false);
    half_period(bus);

    const uint16_t tx = ((uint16_t)selector << 8) | data;
    uint16_t rx = 0;
    bool ok = true;
    for (uint16_t mask = 1u << 12; mask; mask >>= 1) {
        bool level;
        drive(bus, SPI_PIN_MOSI, (tx & mask) != 0);
        half_period(bus);
        if (!bus->ops->sample_miso(bus->ctx, &level)) {
            ok = false;
            break;
        }
        rx = (uint16_t)((rx << 1) | (unsigned)level);
        clock_high_then_low(bus);
    }
    if (ok) {
        // A tolerated legacy clock, not a fourteenth response bit.
        drive(bus, SPI_PIN_MOSI, false);
        half_period(bus);
        clock_high_then_low(bus);
        reply->flags = (uint8_t)(rx >> 8);
        reply->data = (uint8_t)rx;
    }

    half_period(bus);
    spi_bitbang_idle(bus);
    half_period(bus);
    return ok;
}