#include "pico/stdlib.h"

int main(void)
{
    const uint led_pin = PICO_DEFAULT_LED_PIN;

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
