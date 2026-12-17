#include "app.h"
#include "board_rp2040.h"
#include "boot-download-v1.h"
#include "protocol.h"
#include "pico/stdlib.h"

_Static_assert(BOOT_DOWNLOAD_V1_LENGTH == ROM_PAYLOAD_SIZE, "unexpected boot stream version");

// Inspect this symbol over SWD; UART RX is reserved for the keyboard.
firmware_app_t rp2040_firmware;

int main(void)
{
    board_init();
    const rom_image_t image = {boot_download_v1, BOOT_DOWNLOAD_V1_LENGTH,
                               BOOT_DOWNLOAD_V1_CRC32, BOOT_DOWNLOAD_V1_SOURCE_ID};
    bool led = true;
    board_led(led);
    uint64_t next_led = time_us_64() + 200000u;
    app_init(&rp2040_firmware, board_spi(), image, board_uart_read, NULL);
    board_start_fpga();
    for (;;) {
        const uint64_t now = time_us_64();
        if (now >= next_led) {
            led = !led;
            board_led(led);
            next_led = now + 1000000u;
        }
        app_step(&rp2040_firmware, now);
        tight_loop_contents();
    }
}
