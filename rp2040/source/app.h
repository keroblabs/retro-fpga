#ifndef RETRO_RP2040_APP_H
#define RETRO_RP2040_APP_H

#include "iomem.h"
#include "keyboard.h"
#include "hid_input.h"

typedef bool (*app_uart_read_fn)(void *ctx, uint8_t *data, uint8_t *errors);

typedef enum {
    APP_WAIT_BOOT, APP_SETUP_PADDLES, APP_DOWNLOADING, APP_DOWNLOAD_COMPLETE, APP_FAULT,
} app_stage_t;

typedef enum {
    APP_NO_FAULT, APP_FAULT_WIRE, APP_FAULT_PENDING, APP_FAULT_BYTE_TIMEOUT,
    APP_FAULT_BOOT_TIMEOUT, APP_FAULT_STATE, APP_FAULT_IMAGE, APP_FAULT_RESTART,
} app_fault_t;

typedef struct {
    app_stage_t stage;
    app_fault_t fault;
    uint8_t last_selector, last_flags, last_data, paddles_set;
    uint32_t frames, invalid_frames, boot_attempts, boot_bytes_consumed;
    uint64_t download_us;
} app_diagnostics_t;

typedef struct {
    spi_bus_t spi;
    app_uart_read_fn uart_read;
    void *uart_ctx;
    iomem_t iomem;
    keyboard_t keyboard;
    app_diagnostics_t diag;
    bool key_slot_free, input_slot_free, sent_akd;
    hid_input_t hid;
    uint8_t sent_input[3], input_cursor;
    uint64_t reset_until, cold_until;
} firmware_app_t;

void app_init(firmware_app_t *app, spi_bus_t bus, rom_image_t image,
              app_uart_read_fn uart_read, void *uart_ctx);
// One cooperative step. At most one frame; no mailbox wait inside a step.
void app_step(firmware_app_t *app, uint64_t now_us);

#endif