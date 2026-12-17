#include "board_rp2040.h"
#include "protocol.h"
#include "pico/stdlib.h"
#include "hardware/address_mapped.h"
#include "hardware/structs/timer.h"
#if RETRO_ENABLE_KEYBOARD_UART
#include "keyboard.h"
#include "keyboard_rx.pio.h"
#include "hardware/clocks.h"

enum { KEYBOARD_PIO_SM = 0 };

static void init_keyboard_rx(void)
{
    const uint pin = RETRO_KEYBOARD_RX_PIN;
    // PIO can read the pad without owning its output mux. Keep GPIO18 a
    // plain SIO input and leave GPIO17 and all other JTAG pins untouched.
    gpio_init(pin);
    gpio_pull_up(pin);

    pio_sm_claim(pio0, KEYBOARD_PIO_SM);
    const int offset = pio_add_program(pio0, &keyboard_rx_program);
    hard_assert(offset >= 0);
    pio_sm_config config = keyboard_rx_program_get_default_config((uint)offset);
    sm_config_set_in_pins(&config, pin);
    sm_config_set_jmp_pin(&config, pin);
    sm_config_set_in_shift(&config, true, false, 32);
    sm_config_set_fifo_join(&config, PIO_FIFO_JOIN_RX);
    const uint32_t sample_hz = RETRO_KEYBOARD_BAUD * keyboard_rx_TICKS_PER_BIT;
    const uint64_t div256 = ((uint64_t)clock_get_hz(clk_sys) * 256u + sample_hz / 2u) / sample_hz;
    hard_assert(div256 >= 256u && div256 < (65536u * 256u));
    sm_config_set_clkdiv_int_frac8(&config, (uint32_t)(div256 >> 8), (uint8_t)div256);
    const int result = pio_sm_init(pio0, KEYBOARD_PIO_SM, (uint)offset, &config);
    hard_assert(result == PICO_OK);
    pio_sm_set_enabled(pio0, KEYBOARD_PIO_SM, true);
}
#endif

void board_init(void)
{
    // The SDK resets TIMER before main(). A halted core 1 must not stop
    // the shared timer; preserve the core 0 debug-pause setting.
    hw_clear_bits(&timer_hw->dbgpause, TIMER_DBGPAUSE_DBG1_BITS);

    const uint32_t cs_mask = 1u << RETRO_SPI_CS_PIN;
    const uint32_t spi_out = cs_mask | (1u << RETRO_SPI_SCK_PIN) | (1u << RETRO_SPI_MOSI_PIN);
    gpio_init_mask(spi_out | (1u << RETRO_SPI_MISO_PIN));
    // gpio_init_mask leaves all four pins as inputs. Set the idle latches
    // first so there is no CS assertion or SCK edge when enabling outputs.
    gpio_put_masked(spi_out, cs_mask);
    gpio_set_dir_out_masked(spi_out);

    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_put(PICO_DEFAULT_LED_PIN, false);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);

#if RETRO_ENABLE_KEYBOARD_UART
    init_keyboard_rx();
#endif
}

static void drive(void *ctx, spi_pin_t pin, bool level)
{
    (void)ctx;
    static const uint8_t pins[] = {RETRO_SPI_CS_PIN, RETRO_SPI_SCK_PIN, RETRO_SPI_MOSI_PIN};
    gpio_put(pins[pin], level);
}

static bool sample_miso(void *ctx, bool *level)
{
    (void)ctx;
    *level = gpio_get(RETRO_SPI_MISO_PIN);
    return true;
}

static void delay_us(void *ctx, uint32_t us)
{
    (void)ctx;
    // The first timer read can be just before a tick. Round up by one
    // tick so even the shortest physical interval is at least us.
    busy_wait_us_32(us + 1u);
}

spi_bus_t board_spi(void)
{
    static const spi_gpio_ops_t ops = {drive, sample_miso, delay_us};
    _Static_assert(RETRO_SPI_HALF_PERIOD_US >= SPI_MIN_HALF_PERIOD_US, "SPI must not exceed 250 kHz");
    return (spi_bus_t){.ops = &ops, .half_period_us = RETRO_SPI_HALF_PERIOD_US};
}

bool board_uart_read(void *ctx, uint8_t *data, uint8_t *errors)
{
    (void)ctx;
#if RETRO_ENABLE_KEYBOARD_UART
    const uint32_t overrun = 1u << (PIO_FDEBUG_RXSTALL_LSB + KEYBOARD_PIO_SM);
    if (pio0->fdebug & overrun) {
        // Report a loss event without consuming an unrelated FIFO byte.
        pio0->fdebug = overrun;
        *data = 0;
        *errors = KEYBOARD_UART_OVERRUN;
        return true;
    }
    if (!pio_sm_is_rx_fifo_empty(pio0, KEYBOARD_PIO_SM)) {
        const uint32_t rx = pio_sm_get(pio0, KEYBOARD_PIO_SM);
        *data = (uint8_t)(rx >> 23);
        *errors = (rx >> 31) ? 0 : KEYBOARD_UART_FRAMING;
        return true;
    }
#else
    (void)data;
    (void)errors;
#endif
    return false;
}

void board_led(bool on)
{
    gpio_put(PICO_DEFAULT_LED_PIN, on);
}