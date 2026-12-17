#pragma once

#include <cstdint>
#include <stdexcept>

extern "C" {
#include "app.h"
#include "protocol.h"
}

inline constexpr unsigned CLOCK_HZ = INTEGRATION_CLOCK_HZ;
inline constexpr unsigned CPU_PERIOD = CLOCK_HZ == 50350000 ? 48 : 96;

inline void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

// Test-only adapter. GPIO samples come only from the actual Verilated MISO
// pin. Preserve fractional oscillator periods across each timer delay.
template<class Board> struct PinSpi {
    Board& board;
    uint64_t remainder = 0;

    void delay(uint32_t us)
    {
        remainder += uint64_t{us} * CLOCK_HZ;
        board.advance(unsigned(remainder / 1000000));
        remainder %= 1000000;
    }

    spi_bus_t bus(uint32_t half_period = SPI_MIN_HALF_PERIOD_US)
    {
        static const spi_gpio_ops_t ops = {
            [](void* ctx, spi_pin_t pin, bool level) {
                static_cast<PinSpi*>(ctx)->board.set_pin(pin, level);
            },
            [](void* ctx, bool* level) -> bool {
                *level = static_cast<PinSpi*>(ctx)->board.p.spi_miso;
                return true;
            },
            [](void* ctx, uint32_t us) { static_cast<PinSpi*>(ctx)->delay(us); },
        };
        return {&ops, this, half_period};
    }
};