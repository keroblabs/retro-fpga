#include "app.h"
#include "paddles.h"
#include "protocol.h"

static void fault(firmware_app_t *app, app_fault_t why)
{
    app->diag.stage = APP_FAULT;
    app->diag.fault = why;
    spi_bitbang_idle(&app->spi);
}

static bool transfer(void *ctx, uint8_t selector, uint8_t data, spi_reply_t *reply)
{
    firmware_app_t *app = ctx;
    app->diag.last_selector = selector;
    ++app->diag.frames;
    if (spi_bitbang_frame(&app->spi, selector, data, reply)) {
        app->diag.last_flags = reply->flags;
        app->diag.last_data = reply->data;
        if (!(reply->flags & ~SPI_FLAGS_MASK) &&
            (reply->data == SPI_UNUSED_REPLY ||
             (selector == SPI_APL2CTRL && (reply->flags & SPI_FLAG_REQUEST))))
            return true;
    }
    ++app->diag.invalid_frames;
    return false;
}

static void drain_uart(firmware_app_t *app, uint64_t now_us)
{
    if (app->uart_read) {
        uint8_t data, errors;
        // Bound the work even on a noisy link or with a buffered adapter.
        for (unsigned n = 0; n < 32 && app->uart_read(app->uart_ctx, &data, &errors); ++n)
            keyboard_input(&app->keyboard, data, errors, now_us,
                           app->diag.stage == APP_DOWNLOAD_COMPLETE);
    }
}

void app_init(firmware_app_t *app, spi_bus_t bus, rom_image_t image,
              app_uart_read_fn uart_read, void *uart_ctx)
{
    *app = (firmware_app_t){.spi = bus, .uart_read = uart_read, .uart_ctx = uart_ctx};
    spi_bitbang_idle(&app->spi);
    iomem_init(&app->iomem, image);
}

static app_fault_t event_fault(iomem_event_t event)
{
    switch (event) {
    case IOMEM_LINK_UNREADY: case IOMEM_BAD_FRAME: return APP_FAULT_WIRE;
    case IOMEM_UNEXPECTED_PENDING: return APP_FAULT_PENDING;
    case IOMEM_BYTE_TIMEOUT: return APP_FAULT_BYTE_TIMEOUT;
    case IOMEM_BOOT_TIMEOUT: return APP_FAULT_BOOT_TIMEOUT;
    case IOMEM_BAD_STATE: return APP_FAULT_STATE;
    default: return APP_NO_FAULT;
    }
}

void app_step(firmware_app_t *app, uint64_t now_us)
{
    app_diagnostics_t *d = &app->diag;
    drain_uart(app, now_us);
    if (d->stage == APP_FAULT)
        return;

    spi_reply_t reply;
    if (d->stage == APP_SETUP_PADDLES) {
        uint8_t selector, value;
        const app_fault_t why = event_fault(iomem_deadline(&app->iomem, now_us));
        if (why != APP_NO_FAULT)
            fault(app, why);
        else if (!paddles_frame(d->paddles_set, &selector, &value))
            fault(app, APP_FAULT_STATE);
        else if (!transfer(app, selector, value, &reply))
            fault(app, APP_FAULT_WIRE);
        else if (reply.flags & (SPI_FLAG_REQUEST | SPI_FLAG_RESPONSE | SPI_FLAG_KEY))
            fault(app, APP_FAULT_PENDING);
        else if (++d->paddles_set == PADDLE_SETUP_FRAMES)
            d->stage = APP_DOWNLOADING;
        return;
    }

    if (app->key_slot_free) {
        // Authorized by the previous idle status poll, never during IOMEM.
        app->key_slot_free = false;
        if (!transfer(app, SPI_KEYBOARD, keyboard_front(&app->keyboard), &reply))
            fault(app, APP_FAULT_WIRE);
        else if (reply.flags & SPI_FLAG_KEY)
            fault(app, APP_FAULT_PENDING);
        else
            app->keyboard.in_flight = true;
        return;
    }

    const iomem_event_t event = iomem_step(&app->iomem, now_us, transfer, app);
    if (d->stage == APP_DOWNLOADING)
        d->boot_bytes_consumed = app->iomem.consumed;
    if (event == IOMEM_LINK_UNREADY && !app->iomem.commands)
        return; // No known link yet: constant MISO is not proof of readiness.

    const app_fault_t why = event_fault(event);
    if (why != APP_NO_FAULT)
        fault(app, why);
    else if (event == IOMEM_BOOT_STARTED) {
        if (d->boot_attempts) {
            fault(app, APP_FAULT_RESTART);
            return;
        }
        ++d->boot_attempts;
        keyboard_flush(&app->keyboard);
        d->stage = APP_SETUP_PADDLES;
    } else if (event == IOMEM_BOOT_FINISHED) {
        d->download_us = now_us - app->iomem.active_since;
        // Drop input that may have entered the hardware FIFO in the final
        // status frame as well as input received during the rest of boot.
        drain_uart(app, now_us);
        keyboard_flush(&app->keyboard);
        if (app->iomem.image_available)
            d->stage = APP_DOWNLOAD_COMPLETE;
        else
            fault(app, APP_FAULT_IMAGE);
    } else if (event == IOMEM_IDLE_POLL) {
        if (d->stage == APP_DOWNLOAD_COMPLETE)
            app->key_slot_free = keyboard_poll(&app->keyboard, (d->last_flags & SPI_FLAG_KEY) != 0);
        else if (d->last_flags & SPI_FLAG_KEY)
            fault(app, APP_FAULT_RESTART);
    }
}