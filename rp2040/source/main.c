#include "pico/stdlib.h"
#include "hardware/address_mapped.h"
#include "hardware/structs/timer.h"

int main(void)
{
    const uint led_pin = PICO_DEFAULT_LED_PIN;

    // The SDK resets TIMER before main(). During single-core SWD bring-up,
    // core 1 can remain halted. Keep the shared timer running in that case,
    // while preserving the core 0 debug-pause setting.
    hw_clear_bits(&timer_hw->dbgpause, TIMER_DBGPAUSE_DBG1_BITS);

    // D1 is dedicated to the RP2040. Do not drive FPGA-facing GPIO.
    gpio_init(led_pin);
    gpio_put(led_pin, 0);
    gpio_set_dir(led_pin, GPIO_OUT);

    for (;;)
    {
        gpio_put(led_pin, 1);
        sleep_ms(200);
        gpio_put(led_pin, 0);
        sleep_ms(200);
    }
}
