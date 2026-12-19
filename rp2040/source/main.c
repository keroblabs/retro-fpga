#include "app.h"
#include "board_rp2040.h"
#include "boot-download-v1.h"
#include "protocol.h"
#include "pico/stdlib.h"
#ifdef RETRO_ENABLE_ETHERNET
#include "ethernet.h"
#include "network_time.h"
#endif
#ifdef RETRO_USB_HOST_INTEGRATED
#include "keyboard_host.h"
#endif

_Static_assert(BOOT_DOWNLOAD_V1_LENGTH == ROM_PAYLOAD_SIZE, "unexpected boot stream version");

// Inspect this symbol over SWD; native USB is the normal input transport.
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
#ifdef RETRO_ENABLE_ETHERNET
    iomem_set_clock_source(&rp2040_firmware.iomem,network_time_read);
#endif
    board_start_fpga();
#ifdef RETRO_ENABLE_ETHERNET
    bool ethernet_started = false;
#endif
#ifdef RETRO_USB_HOST_INTEGRATED
    // Initialize after the FPGA is released; do not run potentially blocking
    // USB enumeration while the boot loader has an active mailbox deadline.
    bool usb_started = false;
#endif
    for (;;) {
        const uint64_t now = time_us_64();
        if (now >= next_led
#ifdef RETRO_USB_HOST_INTEGRATED
            && !usb_started
#endif
        ) {
            led = !led;
            board_led(led);
            next_led = now + 1000000u;
        }
        app_step(&rp2040_firmware, now);
#ifdef RETRO_USB_HOST_INTEGRATED
        if (rp2040_firmware.diag.stage == APP_DOWNLOAD_COMPLETE && !usb_started) {
            usb_host_start(&rp2040_firmware);
            usb_started = true;
        }
        if (usb_started && rp2040_firmware.iomem.phase == IOMEM_IDLE)
            usb_host_task();
#endif
#ifdef RETRO_ENABLE_ETHERNET
        if ((rp2040_firmware.diag.stage == APP_DOWNLOAD_COMPLETE &&
             rp2040_firmware.iomem.phase == IOMEM_IDLE) ||
            (ethernet_started && rp2040_firmware.diag.stage == APP_FAULT)) {
            if (!ethernet_started) {
                ethernet_init();
                ethernet_started = true;
            }
            ethernet_task(time_us_64(), &rp2040_firmware);
        }
#endif
        tight_loop_contents();
    }
}
