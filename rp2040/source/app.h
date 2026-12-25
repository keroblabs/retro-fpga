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

typedef enum {
    APP_REMOTE_RESET_IDLE, APP_REMOTE_RESET_PENDING, APP_REMOTE_RESET_GUARD,
    APP_REMOTE_RESET_DONE, APP_REMOTE_RESET_FAILED,
} app_remote_reset_t;

typedef enum {
    APP_CPU_DEBUG_IDLE, APP_CPU_DEBUG_PENDING, APP_CPU_DEBUG_DONE, APP_CPU_DEBUG_FAILED,
} app_cpu_debug_t;

typedef struct {
    spi_bus_t spi;
    app_uart_read_fn uart_read;
    void *uart_ctx;
    iomem_t iomem;
    keyboard_t keyboard;
    app_diagnostics_t diag;
    bool key_slot_free, input_slot_free, sent_akd;
    hid_input_t hid;
    uint8_t sent_input[5], input_cursor;
    uint64_t reset_until, cold_until, remote_reset_deadline;
    app_remote_reset_t remote_reset;
    app_cpu_debug_t cpu_debug;
    bool cpu_debug_started, cpu_debug_slot;
    uint16_t cpu_debug_count;
    uint8_t cpu_debug_data[CPU_DEBUG_SIZE];
    uint64_t cpu_debug_deadline;
} firmware_app_t;

void app_init(firmware_app_t *app, spi_bus_t bus, rom_image_t image,
              app_uart_read_fn uart_read, void *uart_ctx);
// Queue one plain CPU reset, never perform SPI from a network callback.
// Refuse while booting/faulted, another reset is active, or SW0/SW1 are held.
bool app_request_cpu_reset(firmware_app_t *app, uint64_t now_us);
// One cooperative step. At most one frame; no mailbox wait inside a step.
bool app_request_cpu_debug(firmware_app_t *app, uint64_t now_us);
void app_step(firmware_app_t *app, uint64_t now_us);

#endif