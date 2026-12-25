#include "app.h"
#include "paddles.h"
#include "protocol.h"

static void fault(firmware_app_t *app, app_fault_t why)
{
    app->diag.stage = APP_FAULT;
    app->diag.fault = why;
    if (app->remote_reset == APP_REMOTE_RESET_PENDING ||
        app->remote_reset == APP_REMOTE_RESET_GUARD)
        app->remote_reset = APP_REMOTE_RESET_FAILED;
}

static bool transfer(void *ctx, uint8_t selector, uint8_t data, spi_reply_t *reply)
{
    firmware_app_t *app = ctx;
    app->diag.last_selector = selector;
    ++app->diag.frames;
    if (spi_frame(&app->spi, selector, data, reply)) {
        app->diag.last_flags = reply->flags;
        app->diag.last_data = reply->data;
        if (!(reply->flags & ~SPI_FLAGS_MASK) &&
            (reply->data == SPI_UNUSED_REPLY ||
             (selector == SPI_APL2CTRL && (reply->flags & SPI_FLAG_REQUEST)) ||
             selector == SPI_VBL_COUNT || selector == SPI_CPU_DEBUG_READ))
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
                           app->diag.stage == APP_DOWNLOAD_COMPLETE && !app->reset_until);
    }
}

void app_init(firmware_app_t *app, spi_bus_t bus, rom_image_t image,
              app_uart_read_fn uart_read, void *uart_ctx)
{
    *app = (firmware_app_t){.spi = bus, .uart_read = uart_read, .uart_ctx = uart_ctx};
    iomem_init(&app->iomem, image);
    hid_input_init(&app->hid);
    app->hid.mouse = &app->iomem.mouse;
    for (unsigned i = 0; i < 4; ++i) app->sent_input[i] = 128;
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

static bool reset_conflict(const firmware_app_t *app, uint64_t now_us)
{
    return app->hid.reset != INPUT_RESET_NONE || app->reset_until ||
        now_us < app->cold_until || (hid_input_buttons(&app->hid) & 3u) ||
        (app->sent_input[4] & 3u);
}

bool app_request_cpu_reset(firmware_app_t *app, uint64_t now_us)
{
    if (app->diag.stage != APP_DOWNLOAD_COMPLETE ||
        app->remote_reset == APP_REMOTE_RESET_PENDING ||
        app->remote_reset == APP_REMOTE_RESET_GUARD ||
        reset_conflict(app, now_us))
        return false;
    app->remote_reset = APP_REMOTE_RESET_PENDING;
    app->remote_reset_deadline = now_us + 1000000u;
    return true;
}

static bool issue_cpu_reset(firmware_app_t *app, uint64_t now_us)
{
    spi_reply_t reply;
    if (!transfer(app, SPI_CPU_RESET, SPI_CPU_RESET_PULSE, &reply)) {
        fault(app, APP_FAULT_WIRE);
        return false;
    }
    app->hid.repeat_key = 0;
    mouse_card_reset(&app->iomem.mouse);
    app->iomem.sent_mouse_irq = app->iomem.vbl_valid = false;
    app->iomem.mouse_irq_inhibit = app->iomem.mouse_irq_once = false;
    app->iomem.next_vbl_poll = 0;
    keyboard_flush(&app->keyboard);
    // RTL clears the mailbox during a 16-CPU-period reset pulse.
    app->reset_until = now_us + 1000u;
    return true;
}

// Exactly one input frame after an idle IOMEM poll. Round-robin prevents
// sustained motion from starving typing or button release.
static void service_input(firmware_app_t *app, uint64_t now_us)
{
    spi_reply_t reply;
    const bool key_free = app->key_slot_free;
    app->key_slot_free = app->input_slot_free = false;
    uint8_t buttons = hid_input_buttons(&app->hid);
    if (app->hid.reset == INPUT_RESET_COLD || now_us < app->cold_until)
        buttons |= 1;
    const uint8_t values[] = {app->hid.paddle[0], app->hid.paddle[1],
                              app->hid.paddle[2], app->hid.paddle[3], buttons};
    const uint8_t selectors[] = {SPI_PDL0, SPI_PDL1, SPI_PDL2, SPI_PDL3, SPI_BUTTONS};

    // Publish a changed physical key level even when the Apple strobe is
    // still pending. Prioritize this over queued keycodes and gamepad traffic.
    const bool akd = hid_input_any_key_down(&app->hid);
    if (akd != app->sent_akd) {
        if (!transfer(app, SPI_KEYBOARD_AKD, akd ? 1 : 0, &reply))
            fault(app, APP_FAULT_WIRE);
        else
            app->sent_akd = akd;
        return;
    }

    if (app->hid.reset != INPUT_RESET_NONE) {
        // Force SW0 before resetting, even if AltL was released quickly.
        if (app->sent_input[4] != buttons) {
            if (!transfer(app, SPI_BUTTONS, buttons, &reply))
                fault(app, APP_FAULT_WIRE);
            else app->sent_input[4] = buttons;
            return;
        }
        if (!issue_cpu_reset(app, now_us))
            return;
        if (app->hid.reset == INPUT_RESET_COLD)
            app->cold_until = now_us + 250000u;
        app->hid.reset = INPUT_RESET_NONE;
        return;
    }
    if (app->remote_reset == APP_REMOTE_RESET_PENDING) {
        if (reset_conflict(app, now_us))
            app->remote_reset = APP_REMOTE_RESET_FAILED;
        else if (issue_cpu_reset(app, now_us))
            app->remote_reset = APP_REMOTE_RESET_GUARD;
        return;
    }

    for (unsigned n = 0; n < 6; ++n) {
        const unsigned i = (app->input_cursor + n) % 6;
        if (i < 5) {
            if (values[i] == app->sent_input[i]) continue;
            if (!transfer(app, selectors[i], values[i], &reply))
                fault(app, APP_FAULT_WIRE);
            else app->sent_input[i] = values[i];
        } else {
            if (!key_free || !app->keyboard.count) continue;
            if (!transfer(app, SPI_KEYBOARD, keyboard_front(&app->keyboard), &reply))
                fault(app, APP_FAULT_WIRE);
            else if (reply.flags & SPI_FLAG_KEY)
                fault(app, APP_FAULT_PENDING);
            else app->keyboard.in_flight = true;
        }
        app->input_cursor = (uint8_t)((i + 1) % 6);
        return;
    }
}

bool app_request_cpu_debug(firmware_app_t *app, uint64_t now_us)
{
    if (app->diag.stage != APP_DOWNLOAD_COMPLETE ||
        app->cpu_debug == APP_CPU_DEBUG_PENDING || app->reset_until ||
        app->remote_reset == APP_REMOTE_RESET_PENDING ||
        app->hid.reset != INPUT_RESET_NONE)
        return false;
    app->cpu_debug = APP_CPU_DEBUG_PENDING;
    app->cpu_debug_started = app->cpu_debug_slot = false;
    app->cpu_debug_count = 0;
    app->cpu_debug_deadline = now_us + 5000000u;
    return true;
}

static void service_cpu_debug(firmware_app_t *app)
{
    spi_reply_t reply;
    app->cpu_debug_slot = false;
    if (!app->cpu_debug_started) {
        if (!transfer(app, SPI_CPU_DEBUG_SNAPSHOT, CPU_DEBUG_MAGIC, &reply))
            app->cpu_debug = APP_CPU_DEBUG_FAILED;
        else app->cpu_debug_started = true;
        return;
    }
    if (!transfer(app, SPI_CPU_DEBUG_READ, 0, &reply) ||
        (!app->cpu_debug_count && reply.data != CPU_DEBUG_SIGNATURE)) {
        app->cpu_debug = APP_CPU_DEBUG_FAILED;
        return;
    }
    app->cpu_debug_data[app->cpu_debug_count++] = reply.data;
    if (app->cpu_debug_count == CPU_DEBUG_SIZE)
        app->cpu_debug = APP_CPU_DEBUG_DONE;
}

void app_step(firmware_app_t *app, uint64_t now_us)
{
    app_diagnostics_t *d = &app->diag;
    if (app->cpu_debug == APP_CPU_DEBUG_PENDING &&
        (now_us >= app->cpu_debug_deadline || d->stage != APP_DOWNLOAD_COMPLETE ||
         app->reset_until || app->remote_reset == APP_REMOTE_RESET_PENDING ||
         app->hid.reset != INPUT_RESET_NONE))
        app->cpu_debug = APP_CPU_DEBUG_FAILED;
    if (app->remote_reset == APP_REMOTE_RESET_PENDING &&
        (now_us >= app->remote_reset_deadline || reset_conflict(app, now_us)))
        app->remote_reset = APP_REMOTE_RESET_FAILED;
    drain_uart(app, now_us);
    hid_input_tick(&app->hid, &app->keyboard, now_us,
                   d->stage == APP_DOWNLOAD_COMPLETE && !app->reset_until);
    if (app->reset_until) {
        if (now_us < app->reset_until) return;
        app->reset_until = 0;
    }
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

    if (app->input_slot_free) {
        service_input(app, now_us);
        return;
    }

    // One diagnostic byte only after an ordinary idle poll, never in
    // the middle of a mailbox handshake. Interleave so a live Apple
    // and its VBL/keyboard service keep running during trace readout.
    if (app->cpu_debug == APP_CPU_DEBUG_PENDING && app->cpu_debug_slot &&
        app->iomem.phase == IOMEM_IDLE) {
        service_cpu_debug(app);
        return;
    }

    const iomem_event_t event = iomem_step(&app->iomem, now_us, transfer, app);
    if (d->stage == APP_DOWNLOADING)
        d->boot_bytes_consumed = app->iomem.consumed;
    if (event == IOMEM_LINK_UNREADY && !app->iomem.commands)
        return; // No known link yet: constant MISO is not proof of readiness.

    const app_fault_t why = event_fault(event);
    // Completion means the pulse was sent, its guard elapsed, and the
    // first subsequent IOMEM poll returned a valid frame. It is not proof
    // that the Apple CPU has executed its reset vector.
    if (why == APP_NO_FAULT && app->remote_reset == APP_REMOTE_RESET_GUARD &&
        !app->reset_until)
        app->remote_reset = APP_REMOTE_RESET_DONE;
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
        if (d->stage == APP_DOWNLOAD_COMPLETE) {
            app->cpu_debug_slot = app->cpu_debug == APP_CPU_DEBUG_PENDING;
            app->key_slot_free = keyboard_poll(&app->keyboard, (d->last_flags & SPI_FLAG_KEY) != 0);
            const uint8_t buttons = hid_input_buttons(&app->hid) |
                (now_us < app->cold_until ? 1u : 0u);
            app->input_slot_free = app->key_slot_free || app->hid.reset != INPUT_RESET_NONE ||
                app->remote_reset == APP_REMOTE_RESET_PENDING ||
                app->sent_akd != hid_input_any_key_down(&app->hid) ||
                app->sent_input[0] != app->hid.paddle[0] ||
                app->sent_input[1] != app->hid.paddle[1] ||
                app->sent_input[2] != app->hid.paddle[2] ||
                app->sent_input[3] != app->hid.paddle[3] || app->sent_input[4] != buttons;
        } else if (d->last_flags & SPI_FLAG_KEY)
            fault(app, APP_FAULT_RESTART);
    }
}