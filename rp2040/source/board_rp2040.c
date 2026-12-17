#include "board_rp2040.h"
#include "fpga_spi.pio.h"
#include "pico/stdlib.h"
#include "hardware/address_mapped.h"
#include "hardware/clocks.h"
#include "hardware/structs/timer.h"
#if RETRO_ENABLE_KEYBOARD_UART
#include "keyboard.h"
#include "keyboard_rx.pio.h"
#endif

enum { FPGA_SPI_SM = 0, FPGA_RESET_HOLD_US = 10000, FPGA_RESET_SETTLE_US = 10000 };
static absolute_time_t fpga_reset_release_at;

static void init_fpga_spi(void)
{
    _Static_assert(RETRO_SPI_SCK_PIN == RETRO_SPI_CS_PIN + 1, "PIO side-set requires adjacent CS and SCK");
    const uint32_t cs_mask = 1u << RETRO_SPI_CS_PIN;
    const uint32_t outputs = cs_mask | (1u << RETRO_SPI_SCK_PIN) | (1u << RETRO_SPI_MOSI_PIN);
    gpio_init_mask(outputs | (1u << RETRO_SPI_MISO_PIN));
    // Establish idle in SIO, then prepare the same levels in PIO before
    // switching the output mux. MISO stays an input throughout.
    gpio_put_masked(outputs, cs_mask);
    gpio_set_dir_out_masked(outputs);

    // Use PIO1 so FPGA traffic is independent of the keyboard's PIO0 RX.
    pio_sm_claim(pio1, FPGA_SPI_SM);
    const int offset = pio_add_program(pio1, &fpga_spi_program);
    hard_assert(offset >= 0);
    pio_sm_config config = fpga_spi_program_get_default_config((uint)offset);
    sm_config_set_sideset_pins(&config, RETRO_SPI_CS_PIN);
    sm_config_set_out_pins(&config, RETRO_SPI_MOSI_PIN, 1);
    sm_config_set_in_pins(&config, RETRO_SPI_MISO_PIN);
    sm_config_set_out_shift(&config, false, false, 32);
    sm_config_set_in_shift(&config, false, false, 32);
    const uint32_t tick_hz = RETRO_SPI_HZ * fpga_spi_TICKS_PER_BIT;
    // Round up the divider so SCK never exceeds the requested average rate.
    const uint64_t div256 = ((uint64_t)clock_get_hz(clk_sys) * 256u + tick_hz - 1u) / tick_hz;
    hard_assert(div256 >= 256u && div256 < (65536u * 256u));
    sm_config_set_clkdiv_int_frac8(&config, (uint32_t)(div256 >> 8), (uint8_t)div256);
    const int result = pio_sm_init(pio1, FPGA_SPI_SM, (uint)offset, &config);
    hard_assert(result == PICO_OK);
    pio_sm_set_pins_with_mask(pio1, FPGA_SPI_SM, cs_mask, outputs);
    pio_sm_set_pindirs_with_mask(pio1, FPGA_SPI_SM, outputs, outputs);
    pio_gpio_init(pio1, RETRO_SPI_CS_PIN);
    pio_gpio_init(pio1, RETRO_SPI_SCK_PIN);
    pio_gpio_init(pio1, RETRO_SPI_MOSI_PIN);
    pio_sm_set_enabled(pio1, FPGA_SPI_SM, true);
}

#if RETRO_ENABLE_KEYBOARD_UART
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
    // Preserve the pad's reset-default pull-down; never enable a high
    // output until the service is ready for a fresh Apple boot request.
    gpio_init(RETRO_FPGA_RESET_N_PIN);
    gpio_pull_down(RETRO_FPGA_RESET_N_PIN);
    gpio_put(RETRO_FPGA_RESET_N_PIN, false);
    gpio_set_dir(RETRO_FPGA_RESET_N_PIN, GPIO_OUT);

    // The SDK resets TIMER before main(). A halted core 1 must not stop
    // the shared timer; preserve the core 0 debug-pause setting.
    hw_clear_bits(&timer_hw->dbgpause, TIMER_DBGPAUSE_DBG1_BITS);
    fpga_reset_release_at = make_timeout_time_us(FPGA_RESET_HOLD_US + 1u);

    init_fpga_spi();

    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_put(PICO_DEFAULT_LED_PIN, false);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);

#if RETRO_ENABLE_KEYBOARD_UART
    init_keyboard_rx();
#endif
}

void board_start_fpga(void)
{
    // Both delays include an extra tick to cover timer quantization.
    busy_wait_until(fpga_reset_release_at);
    gpio_put(RETRO_FPGA_RESET_N_PIN, true);
    // Leave the bus idle during PLL relock and SPI rearm. This is a startup
    // guard, not a proof of lock; the FPGA also gates reset on PLL lock.
    busy_wait_us_32(FPGA_RESET_SETTLE_US + 1u);
}

static bool exchange(void *ctx, uint16_t tx, uint16_t *rx)
{
    (void)ctx;
    // One word in flight. The PIO returns a word only after driving CS high
    // with SCK/MOSI low, and stalls at that idle state between exchanges.
    pio_sm_put_blocking(pio1, FPGA_SPI_SM, (uint32_t)tx << (32 - SPI_WORD_BITS));
    *rx = (uint16_t)pio_sm_get_blocking(pio1, FPGA_SPI_SM);
    return true;
}

spi_bus_t board_spi(void)
{
    return (spi_bus_t){.exchange = exchange};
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