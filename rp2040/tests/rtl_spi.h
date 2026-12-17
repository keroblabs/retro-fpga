#pragma once

#include <cstdint>
#include <stdexcept>

extern "C" {
#include "app.h"
#include "protocol.h"
#include "spi_bitbang.h"
}

inline constexpr unsigned CLOCK_HZ = INTEGRATION_CLOCK_HZ;
inline constexpr unsigned CPU_PERIOD = CLOCK_HZ == 50350000 ? 48 : 96;

inline void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

// Test-only adapter. GPIO samples come only from the actual Verilated MISO
// pin. Preserve fractional oscillator periods across each PIO tick.
template<class Board> struct PinSpi {
    Board& board;
    uint64_t remainder = 0;
    spi_bitbang_t wire{};

    void delay_ns(uint64_t ns)
    {
        constexpr uint64_t ns_per_second = 1000000000;
        remainder += ns * CLOCK_HZ;
        board.advance(unsigned(remainder / ns_per_second));
        remainder %= ns_per_second;
    }

    void delay_us(uint32_t us) { delay_ns(uint64_t{us} * 1000); }

    spi_bus_t bus(uint32_t half_period_ns = SPI_DEFAULT_HALF_PERIOD_NS)
    {
        static const spi_gpio_ops_t ops = {
            [](void* ctx, spi_pin_t pin, bool level) {
                static_cast<PinSpi*>(ctx)->board.set_pin(pin, level);
            },
            [](void* ctx, bool* level) -> bool {
                *level = static_cast<PinSpi*>(ctx)->board.p.spi_miso;
                return true;
            },
            [](void* ctx, uint32_t ns) { static_cast<PinSpi*>(ctx)->delay_ns(ns); },
        };
        wire = {&ops, this, half_period_ns};
        return {spi_bitbang_exchange, &wire};
    }
};