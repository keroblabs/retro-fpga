/*
 * Native RP2040 USB host bring-up for the QMTECH daughterboard.
 * HID event decoding adapted from Claudomiro's rp2040-usb-host-test
 * (itself based on Pico-PIO-USB host_hid_to_device_cdc, MIT).
 * Single core: TinyUSB task, nonblocking UART drain, LED diagnostics.
 * Diagnostic target is standalone; integrated target forwards validated HID
 * reports to the portable service without UART logging or direct SPI access.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#ifdef RETRO_USB_HOST_NATIVE_TEST
#include "usb_host_mock.h"
#else
#include "hardware/address_mapped.h"
#include "hardware/gpio.h"
#include "hardware/structs/timer.h"
#include "hardware/structs/usb.h"
#include "hardware/timer.h"
#ifndef RETRO_USB_HOST_INTEGRATED
#include "hardware/uart.h"
#endif
#include "pico/stdlib.h"
#include "pico/platform.h"
#include "tusb.h"
#include "host/hcd.h"
#endif
#include "f310.h"
#ifdef RETRO_USB_HOST_INTEGRATED
#include "keyboard_host.h"
static firmware_app_t *service;
static bool input_enabled(void) {
    return service && service->diag.stage == APP_DOWNLOAD_COMPLETE && !service->reset_until;
}
#endif

#define LOG_UART_ID uart0
#define LOG_TX_PIN 16u
#define LOG_RX_PIN 17u
#define LOG_BAUD 115200u
#ifdef RETRO_USB_HOST_STACK_TRACE
#define LOG_RING_SIZE 16384u
#else
#define LOG_RING_SIZE 1024u
#endif
#define HID_STATE_MAX CFG_TUH_HID
#define ENUM_TIMEOUT_MS 8000u
#define RETRY_MS 10u

enum usb_test_stage {
    USB_WAITING = 0, USB_ENUMERATING, USB_ERROR, USB_HID_MOUNTED, USB_REPORT_RECEIVED
};

/* Read with SWD/GDB: symbol usb_host_diag. Only attach/remove counters
 * are written from the event hook (potentially in IRQ context).
 * report_seq is odd during snapshot update, even when complete. */
volatile struct {
    uint32_t stage, initialized, attached, attach_count, detach_count;
    uint32_t timer_dbgpause, loop_count, delay_calls, delay_completed, delay_active_ms;
    uint32_t device_mounts, hid_mounts, keyboard_mounts, hid_unmounts;
    uint32_t reports, keyboard_reports, bad_lengths, rollover_reports;
    uint32_t poll_requests, poll_failures, poll_recoveries, dropped_lines;
    uint32_t usb_frame, usb_sie_status, usb_int_ep_ctrl, usb_buf_status, usb_intr;
    uint32_t report_seq, last_dev, last_instance, last_protocol, last_length;
    uint32_t last_vid, last_pid;
    uint8_t last_report[64];
    uint8_t modifiers, keys[6];
    uint32_t active_devices, active_keyboards, active_mice, active_gamepads;
    uint32_t mouse_reports, gamepad_reports, gamepad_mounts;
    uint8_t mouse_dev, mouse_instance, mouse_buttons;
    int8_t mouse_x, mouse_y, mouse_wheel;
    uint8_t gamepad_dev, gamepad_instance, gamepad_axes[4], gamepad_hat;
    uint16_t gamepad_buttons;
    uint32_t trace_dropped_fragments, trace_truncated_fragments, trace_irq_skipped;
} usb_host_diag;

#ifndef RETRO_USB_HOST_INTEGRATED
static char log_ring[LOG_RING_SIZE];
static unsigned log_head, log_tail, log_count;

/* All ring writes/draining occur in main/task context. No spinlocks. */
static bool log_append(const char *buf, unsigned len)
{
    if (len > LOG_RING_SIZE - log_count) return false;
    for (unsigned i = 0; i < len; ++i) {
        log_ring[log_head] = buf[i];
        log_head = (log_head + 1u) % LOG_RING_SIZE;
    }
    log_count += len;
    return true;
}

/* Reserve the complete record (including CRLF) before writing it. */
static void log_line(const char *fmt, ...)
{
    char buf[192];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    unsigned len = (unsigned)n;
    if (len >= sizeof(buf) - 2u) {
        len = sizeof(buf) - 5u;
        memcpy(buf + len, "...", 3);
        len += 3;
    }
    buf[len++] = '\r';
    buf[len++] = '\n';
    if (!log_append(buf, len)) ++usb_host_diag.dropped_lines;
}

static void log_drain(void)
{
    /* Bounded, nonblocking: never wait for the serial port. */
    for (unsigned i = 0; i < 32u && log_count && uart_is_writable(LOG_UART_ID); ++i) {
        uart_putc_raw(LOG_UART_ID, log_ring[log_tail]);
        log_tail = (log_tail + 1u) % LOG_RING_SIZE;
        --log_count;
    }
}

#ifdef RETRO_USB_HOST_STACK_TRACE
/* TinyUSB HCD also logs from USB IRQ context. Do not format strings, touch
 * UART, or mutate the task-owned ring from an interrupt. The host/class
 * task trace still includes control requests, results and hub changes.
 * TinyUSB prints fragments, so do not append CRLF to individual calls. */
int retro_usb_debug_printf(const char *fmt, ...)
{
    if (__get_current_exception()) {
        ++usb_host_diag.trace_irq_skipped;
        return 0;
    }
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) return n;
    unsigned len = (unsigned)n;
    if (len >= sizeof(buf)) {
        len = sizeof(buf) - 1u;
        ++usb_host_diag.trace_truncated_fragments;
    }
    log_drain();
    if (!log_append(buf, len)) ++usb_host_diag.trace_dropped_fragments;
    return n;
}
#endif

#else
#define log_line(...) ((void)0)
#define log_drain() ((void)0)
#endif

#ifndef RETRO_USB_HOST_INTEGRATED
static const char *hid_key_name(uint8_t keycode)
{
  static const struct { uint8_t id; const char *name; } tbl[] = {
    /* letters */
    {0x04,"A"},{0x05,"B"},{0x06,"C"},{0x07,"D"},{0x08,"E"},{0x09,"F"},{0x0a,"G"},
    {0x0b,"H"},{0x0c,"I"},{0x0d,"J"},{0x0e,"K"},{0x0f,"L"},{0x10,"M"},{0x11,"N"},
    {0x12,"O"},{0x13,"P"},{0x14,"Q"},{0x15,"R"},{0x16,"S"},{0x17,"T"},{0x18,"U"},
    {0x19,"V"},{0x1a,"W"},{0x1b,"X"},{0x1c,"Y"},{0x1d,"Z"},
    /* digits */
    {0x1e,"1"},{0x1f,"2"},{0x20,"3"},{0x21,"4"},{0x22,"5"},{0x23,"6"},{0x24,"7"},
    {0x25,"8"},{0x26,"9"},{0x27,"0"},
    /* control / punctuation (high-confidence ids) */
    {0x28,"ENTER"},{0x29,"ESC"},{0x2a,"BACKSPACE"},{0x2b,"TAB"},{0x2c,"SPACE"},
    /* navigation */
    {0x4a,"HOME"},{0x4d,"END"},{0x4b,"PGUP"},{0x4e,"PGDN"},
    {0x4f,"RIGHT"},{0x50,"LEFT"},{0x51,"DOWN"},{0x52,"UP"},
    {0x49,"INS"},{0x4c,"DEL"},{0x46,"PRINT"},{0x48,"PAUSE"},
    {0x53,"NUMLOCK"},{0x47,"SCROLLLOCK"},
    /* function keys F1..F12 */
    {0x3a,"F1"},{0x3b,"F2"},{0x3c,"F3"},{0x3d,"F4"},{0x3e,"F5"},{0x3f,"F6"},
    {0x40,"F7"},{0x41,"F8"},{0x42,"F9"},{0x43,"F10"},{0x44,"F11"},{0x45,"F12"},
    {0x39,"CAPSLOCK"},{0x65, "MENU"},
  };
  for (unsigned i = 0; i < sizeof(tbl)/sizeof(tbl[0]); i++)
    if (tbl[i].id == keycode) return tbl[i].name;
  static char hexbuf[8];
  snprintf(hexbuf, sizeof(hexbuf), "0x%02X", keycode);
  return hexbuf;
}

// HID report modifier bitmap: b0..b7 = LCTL LSFT LALT LGUI RCTL RSFT RALT RGUI
// (per the USB HID spec / TinyUSB's hid_keyboard_report_t::modifier).
static const char *const modifier_names[8] =
  {"LCTL","LSFT","LALT","LGUI","RCTL","RSFT","RALT","RGUI"};

static void log_modifiers(uint8_t mods)
{
  char modstr[48] = "";
  size_t used = 0;
  for (int b = 0; b < 8; b++) {
    if (mods & (1u << b)) {
      int n = snprintf(modstr + used, sizeof(modstr) - used, " %s", modifier_names[b]);
      if (n > 0 && (size_t)n < sizeof(modstr) - used) used += (size_t)n;
    }
  }
  log_line("            modifiers:%s", modstr[0] ? modstr : " (none)");
}



#endif

typedef enum { KIND_KEYBOARD, KIND_MOUSE, KIND_F310 } hid_kind_t;
typedef struct {
    bool valid, configured, poll_pending, len_warned, seen_report;
    uint8_t dev_addr, instance, protocol;
    hid_kind_t kind;
    uint32_t retry_at;
#ifdef RETRO_USB_HOST_F310_SETTLE
    bool first_poll_deferred;
#endif
    hid_keyboard_report_t prev;
    uint8_t mouse_buttons;
    f310_report_t gamepad;
#ifdef RETRO_USB_HOST_F310_RECOVERY
    uint8_t recovery_phase;
#endif
#ifdef RETRO_USB_HOST_F310_8BYTE
    /* Reserve an entire hardware packet even for the shorter request. */
    _Alignas(4) uint8_t f310_rx[64];
#endif
} hid_slot_t;
static hid_slot_t slots[HID_STATE_MAX];
static bool configured[CFG_TUH_DEVICE_MAX + 1];

static hid_slot_t *slot_find(uint8_t dev_addr, uint8_t instance)
{
    for (unsigned i = 0; i < HID_STATE_MAX; ++i)
        if (slots[i].valid && slots[i].dev_addr == dev_addr && slots[i].instance == instance)
            return &slots[i];
    return NULL;
}

static hid_slot_t *slot_claim(uint8_t dev_addr, uint8_t instance, uint8_t protocol, hid_kind_t kind)
{
    hid_slot_t *s = slot_find(dev_addr, instance);
    if (!s) {
        for (unsigned i = 0; i < HID_STATE_MAX; ++i)
            if (!slots[i].valid) { s = &slots[i]; break; }
    }
    if (!s) return NULL;
    memset(s, 0, sizeof(*s));
    s->valid = true;
    s->dev_addr = dev_addr;
    s->instance = instance;
    s->protocol = protocol;
    s->kind = kind;
    return s;
}

static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

/* TinyUSB 0.18 normally implements this weak hook using sleep_ms().
 * Match the qualified SRAM firmware's direct hardware-timer waits instead:
 * enumeration runs in task context and must not depend on an alarm pool. */
void tusb_time_delay_ms_api(uint32_t ms)
{
    usb_host_diag.delay_calls++;
    usb_host_diag.delay_active_ms = ms;
    busy_wait_ms(ms);
    usb_host_diag.delay_active_ms = 0;
    usb_host_diag.delay_completed++;
}

#ifdef RETRO_USB_HOST_F310_8BYTE
static void f310_raw_complete(tuh_xfer_t *xfer)
{
    hid_slot_t *s = slot_find(xfer->daddr, (uint8_t)xfer->user_data);
    if (!s || !s->configured || s->kind != KIND_F310 || xfer->ep_addr != 0x81) return;
    if (xfer->result == XFER_RESULT_SUCCESS && xfer->actual_len <= sizeof(s->f310_rx)) {
        tuh_hid_report_received_cb(s->dev_addr, s->instance, s->f310_rx,
                                   (uint16_t)xfer->actual_len);
    } else {
        log_line("[F310-8] transfer result=%u length=%lu; retrying",
                 (unsigned)xfer->result, (unsigned long)xfer->actual_len);
        usb_host_diag.poll_failures++;
        s->poll_pending = true;
        s->retry_at = now_ms() + RETRY_MS;
    }
}

static bool f310_request_8byte(hid_slot_t *s)
{
    tuh_xfer_t xfer = {
        .daddr = s->dev_addr, .ep_addr = 0x81,
        .buflen = F310_REPORT_SIZE, .buffer = s->f310_rx,
        .complete_cb = f310_raw_complete, .user_data = s->instance
    };
    return tuh_edpt_xfer(&xfer);
}
#endif

static void request_poll(hid_slot_t *s)
{
    if (!s->configured) return;
#ifdef RETRO_USB_HOST_F310_SETTLE
    if (s->first_poll_deferred) return;
#endif
    bool queued;
#ifdef RETRO_USB_HOST_F310_8BYTE
    if (s->kind == KIND_F310) queued = f310_request_8byte(s);
    else
#endif
    queued = tuh_hid_receive_report(s->dev_addr, s->instance);
    if (queued) {
        usb_host_diag.poll_requests++;
        if (!s->seen_report && usb_host_diag.poll_requests == 1)
            log_line("[HID] first interrupt IN request accepted");
        if (s->poll_pending) {
            usb_host_diag.poll_recoveries++;
            log_line("[HID] polling resumed");
        }
        s->poll_pending = false;
    } else {
        usb_host_diag.poll_failures++;
        if (!s->poll_pending)
            log_line("[HID] receive request failed; retrying");
        s->poll_pending = true;
        s->retry_at = now_ms() + RETRY_MS;
    }
}

/* Start the initial transfer immediately, except in the isolated E5
 * experiment. Keep processing the host task during the settling interval. */
static void start_poll(hid_slot_t *s)
{
#ifdef RETRO_USB_HOST_F310_SETTLE
    if (s->kind == KIND_F310) {
        s->first_poll_deferred = true;
        s->retry_at = now_ms() + 100u;
        log_line("[F310-E5] delaying first IN by 100 ms");
        return;
    }
#endif
    request_poll(s);
}

static void retry_pending_polls(void)
{
    uint32_t now = now_ms();
    for (unsigned i = 0; i < HID_STATE_MAX; ++i) {
        hid_slot_t *s = &slots[i];
        if (!s->valid || (int32_t)(now - s->retry_at) < 0) continue;
#ifdef RETRO_USB_HOST_F310_SETTLE
        if (s->first_poll_deferred) {
            s->first_poll_deferred = false;
            log_line("[F310-E5] settling complete; requesting first IN");
            request_poll(s);
            continue;
        }
#endif
        if (s->poll_pending) request_poll(s);
    }
}

/* The event hook sees both root and downstream events; never treat a
 * downstream removal as root disconnect. No stack calls in IRQ context. */
void tuh_event_hook_cb(uint8_t rhport, uint32_t eventid, bool in_isr)
{
    (void)in_isr;
    if (rhport != 0) return;
    if (eventid == HCD_EVENT_DEVICE_ATTACH) {
        usb_host_diag.attach_count++;
    } else if (eventid == HCD_EVENT_DEVICE_REMOVE) {
        usb_host_diag.detach_count++;
    }
}

// Recompute input ownership from the mounted interfaces. A receiver's mouse
// interface and a standalone mouse can coexist; unplugging either cannot
// release the other device's buttons. The first reporting gamepad owns axes.
static void publish_keyboard(void)
{
    uint8_t mods = 0, keys[6] = {0};
    unsigned count = 0;
    for (unsigned i = 0; i < HID_STATE_MAX; ++i) {
        const hid_slot_t *s = &slots[i];
        if (!s->valid || !s->configured || s->kind != KIND_KEYBOARD) continue;
        mods |= s->prev.modifier;
        for (unsigned k = 0; k < 6; ++k) {
            const uint8_t key = s->prev.keycode[k];
            bool duplicate = false;
            for (unsigned j = 0; j < count; ++j) duplicate |= keys[j] == key;
            if (key && !duplicate && count < sizeof(keys)) keys[count++] = key;
        }
    }
    usb_host_diag.modifiers = mods;
    for (unsigned i = 0; i < sizeof(keys); ++i) usb_host_diag.keys[i] = keys[i];
#ifdef RETRO_USB_HOST_INTEGRATED
    if (service)
        hid_input_keyboard(&service->hid, &service->keyboard, mods, keys,
                           time_us_64(), input_enabled());
#endif
}

static void publish_mouse(const hid_slot_t *source, int8_t x, int8_t y, int8_t wheel)
{
    uint8_t buttons = 0;
    for (unsigned i = 0; i < HID_STATE_MAX; ++i)
        if (slots[i].valid && slots[i].configured && slots[i].kind == KIND_MOUSE)
            buttons |= slots[i].mouse_buttons;
    usb_host_diag.mouse_buttons = buttons;
    usb_host_diag.mouse_dev = source ? source->dev_addr : 0;
    usb_host_diag.mouse_instance = source ? source->instance : 0;
    usb_host_diag.mouse_x = x;
    usb_host_diag.mouse_y = y;
    usb_host_diag.mouse_wheel = wheel;
#ifdef RETRO_USB_HOST_INTEGRATED
    if (service) hid_input_mouse(&service->hid, buttons, x, y, wheel);
#endif
}

static void publish_gamepad(void)
{
    const hid_slot_t *owner = NULL;
    // Keep the currently selected controller while it is present.
    for (unsigned i = 0; i < HID_STATE_MAX; ++i) {
        const hid_slot_t *s = &slots[i];
        if (!s->valid || !s->configured || s->kind != KIND_F310 || !s->seen_report) continue;
        if (!owner) owner = s;
        if (s->dev_addr == usb_host_diag.gamepad_dev &&
            s->instance == usb_host_diag.gamepad_instance) { owner = s; break; }
    }
    const f310_report_t neutral = {.x = 128, .y = 128, .rx = 128, .ry = 128, .hat = 8};
    const f310_report_t *g = owner ? &owner->gamepad : &neutral;
    usb_host_diag.gamepad_dev = owner ? owner->dev_addr : 0;
    usb_host_diag.gamepad_instance = owner ? owner->instance : 0;
    usb_host_diag.gamepad_axes[0] = g->rx;
    usb_host_diag.gamepad_axes[1] = g->ry;
    usb_host_diag.gamepad_axes[2] = g->x;
    usb_host_diag.gamepad_axes[3] = g->y;
    usb_host_diag.gamepad_hat = g->hat;
    usb_host_diag.gamepad_buttons = g->buttons;
#ifdef RETRO_USB_HOST_INTEGRATED
    if (service) {
        if (owner) hid_input_gamepad(&service->hid, g);
        else hid_input_gamepad_removed(&service->hid);
    }
#endif
}

static void refresh_counts(void)
{
    usb_host_diag.active_devices = 0;
    usb_host_diag.active_keyboards = usb_host_diag.active_mice = usb_host_diag.active_gamepads = 0;
    for (unsigned i = 1; i <= CFG_TUH_DEVICE_MAX; ++i)
        if (configured[i]) ++usb_host_diag.active_devices;
    for (unsigned i = 0; i < HID_STATE_MAX; ++i) {
        if (!slots[i].valid || !slots[i].configured) continue;
        switch (slots[i].kind) {
        case KIND_KEYBOARD: ++usb_host_diag.active_keyboards; break;
        case KIND_MOUSE: ++usb_host_diag.active_mice; break;
        case KIND_F310: ++usb_host_diag.active_gamepads; break;
        }
    }
}

static void slot_remove(hid_slot_t *s)
{
    hid_kind_t kind = s->kind;
    memset(s, 0, sizeof(*s));
    switch (kind) {
    case KIND_KEYBOARD: publish_keyboard(); break;
    case KIND_MOUSE: publish_mouse(NULL, 0, 0, 0); break;
    case KIND_F310: publish_gamepad(); break;
    }
}

#ifdef RETRO_USB_HOST_STACK_TRACE
static int f310_find_in_slot(uint8_t dev_addr)
{
    uint32_t target = dev_addr | (1u << USB_ADDR_ENDP1_ENDPOINT_LSB);
    uint32_t mask = USB_ADDR_ENDP1_ADDRESS_BITS | USB_ADDR_ENDP1_ENDPOINT_BITS |
                    USB_ADDR_ENDP1_INTEP_DIR_BITS;
    for (unsigned i = 0; i < USB_HOST_INTERRUPT_ENDPOINTS; ++i) {
        if ((usb_hw->int_ep_addr_ctrl[i] & mask) == target) return (int)i;
    }
    return -1;
}

static void f310_prefill_dpram(uint8_t dev_addr)
{
    int slot = f310_find_in_slot(dev_addr);
    if (slot < 0) return;
    uint32_t off = usbh_dpram->int_ep_ctrl[slot].ctrl & 0xFFFFu;
    if (off > USB_DPRAM_SIZE - 64u) return;
    volatile uint8_t *p = ((volatile uint8_t *)usbh_dpram) + off;
    for (unsigned i = 0; i < 64u; ++i) p[i] = 0xAAu;
    log_line("[DPRAM] prefilled slot=%d off=0x%04lX with 0xAA", slot + 1, (unsigned long)off);
}

static void f310_dump_dpram(uint8_t dev_addr)
{
    int slot = f310_find_in_slot(dev_addr);
    if (slot < 0) return;
    uint32_t off = usbh_dpram->int_ep_ctrl[slot].ctrl & 0xFFFFu;
    if (off > USB_DPRAM_SIZE - 64u) return;
    volatile uint8_t *p = ((volatile uint8_t *)usbh_dpram) + off;
    for (unsigned row = 0; row < 64u; row += 16u) {
        char hex[64];
        for (unsigned j = 0; j < 16u; ++j)
            snprintf(hex + j * 3u, sizeof(hex) - j * 3u, "%02X ", p[row + j]);
        log_line("[DPRAM] %02X: %s", row, hex);
    }
}

/* Snapshot the native HCD hardware slots, not the HID interface numbers.
 * A snapshot is observational and can race a transfer completion. */
static void trace_interrupt_endpoints(const char *phase)
{
    uint32_t sie = usb_hw->sie_status;
    uint32_t active = usb_hw->int_ep_ctrl;
    log_line("[EPREG] %s SIE=%08lX ACTIVE=%08lX STALL_NAK=%08lX NAK_POLL=%08lX",
             phase, (unsigned long)sie, (unsigned long)active,
             (unsigned long)usb_hw->ep_nak_stall_status,
             (unsigned long)usb_hw->nak_poll);
    for (unsigned i = 0; i < USB_HOST_INTERRUPT_ENDPOINTS; ++i) {
        uint32_t addr = usb_hw->int_ep_addr_ctrl[i];
        if (!(addr & USB_ADDR_ENDP1_ADDRESS_BITS)) continue;
        log_line("[EPREG] slot=%u active=%u ADDR=%08lX CTRL=%08lX BUF=%08lX",
                 i + 1u, (unsigned)((active >> (i + 1u)) & 1u),
                 (unsigned long)addr,
                 (unsigned long)usbh_dpram->int_ep_ctrl[i].ctrl,
                 (unsigned long)usbh_dpram->int_ep_buffer_ctrl[i].ctrl);
    }
    if (strcmp(phase, "periodic") == 0) {
        for (unsigned i = 0; i < HID_STATE_MAX; ++i) {
            if (slots[i].valid && slots[i].configured && slots[i].kind == KIND_F310) {
                f310_dump_dpram(slots[i].dev_addr);
                f310_prefill_dpram(slots[i].dev_addr);
                break;
            }
        }
        /* Clear WC error/handshake bits so next snapshot shows recurring events. */
        hw_clear_bits(&usb_hw->sie_status,
                      USB_SIE_STATUS_DATA_SEQ_ERROR_BITS |
                      USB_SIE_STATUS_ACK_REC_BITS |
                      USB_SIE_STATUS_STALL_REC_BITS |
                      USB_SIE_STATUS_NAK_REC_BITS |
                      USB_SIE_STATUS_RX_TIMEOUT_BITS |
                      USB_SIE_STATUS_RX_OVERFLOW_BITS |
                      USB_SIE_STATUS_BIT_STUFF_ERROR_BITS |
                      USB_SIE_STATUS_CRC_ERROR_BITS);
    }
}
#ifdef RETRO_USB_HOST_F310_RECOVERY
/* Two bounded, opt-in experiments with a directly attached F310 only.
 * Keep the HCD-owned buffer, DATA PID and pending transfer intact. Do not
 * call the unimplemented RP2040 abort or fabricate a completion event. */
static void f310_recovery_probe(void)
{
    const uint32_t errors = USB_SIE_STATUS_CRC_ERROR_BITS |
                            USB_SIE_STATUS_RX_OVERFLOW_BITS;
    if (usb_host_diag.active_devices != 1 || usb_host_diag.active_gamepads != 1 ||
        tuh_mounted(CFG_TUH_DEVICE_MAX + 1) || !hcd_port_connect_status(0)) return;
    for (unsigned n = 0; n < HID_STATE_MAX; ++n) {
        hid_slot_t *s = &slots[n];
        if (!s->valid || !s->configured || s->kind != KIND_F310 ||
            s->seen_report || s->recovery_phase >= 2 ||
            tuh_hid_receive_ready(s->dev_addr, s->instance)) continue;
        uint32_t target = s->dev_addr | (1u << USB_ADDR_ENDP1_ENDPOINT_LSB);
        uint32_t out = s->dev_addr | (2u << USB_ADDR_ENDP1_ENDPOINT_LSB) |
                       USB_ADDR_ENDP1_INTEP_DIR_BITS;
        uint32_t active = usb_hw->int_ep_ctrl;
        unsigned in = USB_HOST_INTERRUPT_ENDPOINTS;
        for (unsigned i = 0; i < USB_HOST_INTERRUPT_ENDPOINTS; ++i) {
            if (!(active & (1u << (i + 1u)))) continue;
            uint32_t addr = usb_hw->int_ep_addr_ctrl[i];
            if (addr == target) in = i;
            else if (addr != out || usbh_dpram->int_ep_buffer_ctrl[i].ctrl != 0)
                return; // Not isolated, or OUT has a queued transfer.
        }
        if (in == USB_HOST_INTERRUPT_ENDPOINTS) return;
        uint32_t buf = usbh_dpram->int_ep_buffer_ctrl[in].ctrl;
        if ((buf & (USB_BUF_CTRL_AVAIL | USB_BUF_CTRL_FULL)) != USB_BUF_CTRL_AVAIL)
            return;
        if (s->recovery_phase == 0) {
            uint32_t before = usb_hw->sie_status & errors;
            if (!before) return;
            s->recovery_phase = 1;
            hw_clear_bits(&usb_hw->sie_status, errors);
            log_line("[F310-REC] clear errors before=%08lX after=%08lX",
                     (unsigned long)before, (unsigned long)(usb_hw->sie_status & errors));
        } else {
            s->recovery_phase = 2;
            uint32_t bit = 1u << (in + 1u);
            log_line("[F310-REC] pause slot=%u errors=%08lX BUF=%08lX",
                     in + 1u, (unsigned long)(usb_hw->sie_status & errors),
                     (unsigned long)buf);
            hw_clear_bits(&usb_hw->int_ep_ctrl, bit);
            busy_wait_ms(2); // Let a full-speed frame and in-flight poll drain.
            hw_clear_bits(&usb_hw->sie_status, errors);
            if (hcd_port_connect_status(0) && usb_hw->int_ep_addr_ctrl[in] == target)
                hw_set_bits(&usb_hw->int_ep_ctrl, bit);
            log_line("[F310-REC] resume ACTIVE=%08lX errors=%08lX BUF=%08lX",
                     (unsigned long)usb_hw->int_ep_ctrl,
                     (unsigned long)(usb_hw->sie_status & errors),
                     (unsigned long)usbh_dpram->int_ep_buffer_ctrl[in].ctrl);
        }
        return;
    }
}
#endif
#ifdef RETRO_USB_HOST_F310_IN_ONLY
/* Standalone experiment: disable ONLY the validated F310's unused EP 02
 * hardware poller, before the first IN request. Leave class/endpoint
 * bookkeeping untouched; HCD will close/reset the slot on disconnect. */
static void f310_disable_idle_out(uint8_t dev_addr)
{
    uint32_t target = dev_addr | (2u << USB_ADDR_ENDP1_ENDPOINT_LSB) |
                      USB_ADDR_ENDP1_INTEP_DIR_BITS;
    uint32_t mask = USB_ADDR_ENDP1_ADDRESS_BITS | USB_ADDR_ENDP1_ENDPOINT_BITS |
                    USB_ADDR_ENDP1_INTEP_DIR_BITS;
    for (unsigned i = 0; i < USB_HOST_INTERRUPT_ENDPOINTS; ++i) {
        if ((usb_hw->int_ep_addr_ctrl[i] & mask) != target) continue;
        if (usbh_dpram->int_ep_buffer_ctrl[i].ctrl != 0) {
            log_line("[F310-TEST] OUT slot=%u buffer not idle; unchanged", i + 1u);
            return;
        }
        hw_clear_bits(&usb_hw->int_ep_ctrl, 1u << (i + 1u));
        log_line("[F310-TEST] disabled idle OUT slot=%u dev=%u", i + 1u, dev_addr);
        return;
    }
    log_line("[F310-TEST] OUT slot not found dev=%u", dev_addr);
}
#endif

static void f310_probe_epx(uint8_t dev_addr)
{
    const uint32_t sie_base = USB_SIE_CTRL_SOF_EN_BITS | USB_SIE_CTRL_KEEP_ALIVE_EN_BITS |
                              USB_SIE_CTRL_PULLDOWN_EN_BITS | USB_SIE_CTRL_EP0_INT_1BUF_BITS;
    const uint32_t wc_mask = USB_SIE_STATUS_DATA_SEQ_ERROR_BITS | USB_SIE_STATUS_ACK_REC_BITS |
                             USB_SIE_STATUS_STALL_REC_BITS | USB_SIE_STATUS_NAK_REC_BITS |
                             USB_SIE_STATUS_RX_TIMEOUT_BITS | USB_SIE_STATUS_RX_OVERFLOW_BITS |
                             USB_SIE_STATUS_BIT_STUFF_ERROR_BITS | USB_SIE_STATUS_CRC_ERROR_BITS |
                             USB_SIE_STATUS_TRANS_COMPLETE_BITS;
    const uint32_t err_mask = USB_SIE_STATUS_DATA_SEQ_ERROR_BITS | USB_SIE_STATUS_STALL_REC_BITS |
                              USB_SIE_STATUS_RX_TIMEOUT_BITS | USB_SIE_STATUS_RX_OVERFLOW_BITS |
                              USB_SIE_STATUS_BIT_STUFF_ERROR_BITS | USB_SIE_STATUS_CRC_ERROR_BITS;

    hcd_int_disable(0);
    for (unsigned attempt = 0; attempt < 2u; ++attempt) {
        volatile uint8_t *buf = usbh_dpram->epx_data;
        for (unsigned i = 0; i < 64u; ++i) buf[i] = 0xAAu;
        hw_clear_bits(&usb_hw->buf_status, 1u);
        hw_clear_bits(&usb_hw->sie_status, wc_mask);

        usb_hw->dev_addr_ctrl = (uint32_t)(dev_addr | (1u << USB_ADDR_ENDP_ENDPOINT_LSB));
        usbh_dpram->epx_ctrl = EP_CTRL_ENABLE_BITS | EP_CTRL_INTERRUPT_PER_BUFFER |
                               (TUSB_XFER_INTERRUPT << EP_CTRL_BUFFER_TYPE_LSB) | 0x180u;
        uint32_t bctrl = 64u | USB_BUF_CTRL_LAST | USB_BUF_CTRL_SEL |
                         (attempt ? USB_BUF_CTRL_DATA1_PID : USB_BUF_CTRL_DATA0_PID);
        usbh_dpram->epx_buf_ctrl = bctrl;
        busy_wait_at_least_cycles(12);
        usbh_dpram->epx_buf_ctrl = bctrl | USB_BUF_CTRL_AVAIL;

        uint32_t sctrl = sie_base | USB_SIE_CTRL_RECEIVE_DATA_BITS | USB_SIE_CTRL_SOF_SYNC_BITS;
        usb_hw->sie_ctrl = sctrl;
        busy_wait_at_least_cycles(12);
        usb_hw->sie_ctrl = sctrl | USB_SIE_CTRL_START_TRANS_BITS;

        uint32_t start = now_ms();
        uint32_t bstat = 0, sstat = 0;
        while ((now_ms() - start) < 50u) {
            bstat = usb_hw->buf_status;
            sstat = usb_hw->sie_status;
            if ((bstat & 1u) || (sstat & (USB_SIE_STATUS_TRANS_COMPLETE_BITS | err_mask))) break;
        }
        uint32_t end_bctrl = usbh_dpram->epx_buf_ctrl;
        uint8_t snap[32];
        for (unsigned i = 0; i < 32u; ++i) snap[i] = buf[i];

        usb_hw->sie_ctrl = sie_base | USB_SIE_CTRL_STOP_TRANS_BITS;
        busy_wait_at_least_cycles(12);
        usb_hw->sie_ctrl = sie_base;
        usbh_dpram->epx_buf_ctrl = 0;
        hw_clear_bits(&usb_hw->buf_status, 1u);
        hw_clear_bits(&usb_hw->sie_status, wc_mask);

        log_line("[F310-EPX] #%u BSTAT=%08lX SIE=%08lX BCTRL=%08lX",
                 attempt, (unsigned long)bstat, (unsigned long)sstat, (unsigned long)end_bctrl);
        for (unsigned row = 0; row < 32u; row += 16u) {
            char hex[64];
            for (unsigned j = 0; j < 16u; ++j)
                snprintf(hex + j * 3u, sizeof(hex) - j * 3u, "%02X ", snap[row + j]);
            log_line("[F310-EPX] %02X: %s", row, hex);
        }
        if (!(bstat & 1u)) break;
    }
    hcd_int_enable(0);
}

static void f310_start_interrupt_in(hid_slot_t *s)
{
    trace_interrupt_endpoints("F310 before IN");
    f310_probe_epx(s->dev_addr);
    f310_prefill_dpram(s->dev_addr);
#ifdef RETRO_USB_HOST_F310_8BYTE
    log_line("[F310-8] request=%u endpoint=81", F310_REPORT_SIZE);
#endif
#ifdef RETRO_USB_HOST_F310_IN_ONLY
    f310_disable_idle_out(s->dev_addr);
#endif
    request_poll(s);
    trace_interrupt_endpoints("F310 after IN");
}
#endif

void tuh_mount_cb(uint8_t dev_addr)
{
    if (!dev_addr || dev_addr > CFG_TUH_DEVICE_MAX) return;
    usb_host_diag.device_mounts++;
    configured[dev_addr] = true;
    log_line("[USB] configured dev=%u", dev_addr);

    /* Start interrupt polling only after this device's interfaces configure. */
    for (unsigned i = 0; i < HID_STATE_MAX; ++i)
        if (slots[i].valid && slots[i].dev_addr == dev_addr) {
            slots[i].configured = true;

#ifdef RETRO_USB_HOST_STACK_TRACE
            if (slots[i].kind == KIND_F310) {
                f310_start_interrupt_in(&slots[i]);
                continue;
            }
#endif
            request_poll(&slots[i]);
        }

    refresh_counts();
}

void tuh_umount_cb(uint8_t dev_addr)
{
    if (!dev_addr || dev_addr > CFG_TUH_DEVICE_MAX) return;
    configured[dev_addr] = false;
    // TinyUSB calls this before class-driver unmount, including recursive
    // removals when the hub goes away. Clear only this address, once.
    for (unsigned i = 0; i < HID_STATE_MAX; ++i)
        if (slots[i].valid && slots[i].dev_addr == dev_addr)
            slot_remove(&slots[i]);
    refresh_counts();
    log_line("[USB] removed dev=%u", dev_addr);
}

void tuh_hid_mount_cb(uint8_t dev_addr, uint8_t instance,
                      uint8_t const *desc_report, uint16_t desc_len)
{
    uint8_t protocol = tuh_hid_interface_protocol(dev_addr, instance);
    uint16_t vid = 0, pid = 0;
    tuh_vid_pid_get(dev_addr, &vid, &pid);
    usb_host_diag.last_vid = vid;
    usb_host_diag.last_pid = pid;
    usb_host_diag.hid_mounts++;
    log_line("[HID] mounted dev=%u iface=%u VID:%04X PID:%04X protocol=%u",
             dev_addr, instance, vid, pid, protocol);
    if (!dev_addr || dev_addr > CFG_TUH_DEVICE_MAX) return;
    hid_kind_t kind;
    if (protocol == HID_ITF_PROTOCOL_KEYBOARD) kind = KIND_KEYBOARD;
    else if (protocol == HID_ITF_PROTOCOL_MOUSE) kind = KIND_MOUSE;
    else if (vid == F310_VID && pid == F310_PID &&
             f310_descriptor_matches(desc_report, desc_len)) kind = KIND_F310;
    else {
        log_line("[HID] unsupported interface/descriptor, not polled");
        return;
    }
    hid_slot_t *s = slot_claim(dev_addr, instance, protocol, kind);
    if (!s) {
        log_line("[HID] state table full");
        return;
    }
    if (kind == KIND_KEYBOARD) usb_host_diag.keyboard_mounts++;
    if (kind == KIND_F310) usb_host_diag.gamepad_mounts++;
    log_line("[HID] kind=%u protocol mode=%u descriptor length=%u",
             (unsigned)kind, tuh_hid_get_protocol(dev_addr, instance), desc_len);
    if (configured[dev_addr]) {
        s->configured = true;
        start_poll(s);
    }
    refresh_counts();
}

void tuh_hid_umount_cb(uint8_t dev_addr, uint8_t instance)
{
    hid_slot_t *s = slot_find(dev_addr, instance);
    if (s) slot_remove(s);
    refresh_counts();
    usb_host_diag.hid_unmounts++;
    log_line("[HID] unmounted dev=%u iface=%u", dev_addr, instance);
}

#ifndef RETRO_USB_HOST_INTEGRATED
static bool find_key_in_report(const hid_keyboard_report_t *r, uint8_t kc)
{
    for (unsigned i = 0; i < 6; ++i) if (r->keycode[i] == kc) return true;
    return false;
}

static void log_modifier_diff(uint8_t old, uint8_t cur)
{
    for (unsigned b = 0; b < 8; ++b) {
        uint8_t bit = (uint8_t)(1u << b);
        if ((old ^ cur) & bit)
            log_line("[MOD] %s %s", cur & bit ? "PRESS" : "UP", modifier_names[b]);
    }
}

#endif

static void capture_report(uint8_t dev, uint8_t instance, uint8_t protocol,
                           uint8_t const *report, uint16_t len)
{
    ++usb_host_diag.report_seq;
    usb_host_diag.last_dev = dev;
    usb_host_diag.last_instance = instance;
    usb_host_diag.last_protocol = protocol;
    usb_host_diag.last_length = len;
    for (unsigned i = 0; i < sizeof(usb_host_diag.last_report); ++i)
        usb_host_diag.last_report[i] = i < len ? report[i] : 0;
    ++usb_host_diag.report_seq;
}

void tuh_hid_report_received_cb(uint8_t dev_addr, uint8_t instance,
                                uint8_t const *report, uint16_t len)
{
    hid_slot_t *s = slot_find(dev_addr, instance);
    if (!s || !s->configured) return;
    usb_host_diag.reports++;
    capture_report(dev_addr, instance, s->protocol, report, len);
#ifndef RETRO_USB_HOST_INTEGRATED
    if (!s->seen_report && !s->len_warned) {
        char raw[64] = "";
        unsigned n = len < 16u ? len : 16u;
        for (unsigned i = 0; i < n; ++i)
            snprintf(raw + i * 3u, sizeof(raw) - i * 3u, "%02X ", report[i]);
        log_line("[HID] raw report len=%u: %s", len, raw);
    }
#endif
    if (s->kind == KIND_KEYBOARD) {
        if (len != sizeof(hid_keyboard_report_t)) {
            usb_host_diag.bad_lengths++;
            if (!s->len_warned)
                log_line("[HID] unexpected keyboard report length %u", len);
            s->len_warned = true;
            goto rearm;
        }
        hid_keyboard_report_t cur;
        memcpy(&cur, report, sizeof(cur));
        for (unsigned i = 0; i < 6; ++i) {
            /* ErrorRollOver, POSTFail, ErrorUndefined are not keys. */
            if (cur.keycode[i] >= 1 && cur.keycode[i] <= 3) {
                usb_host_diag.rollover_reports++;
                goto rearm;
            }
        }
        s->seen_report = true;
        usb_host_diag.keyboard_reports++;
#ifndef RETRO_USB_HOST_INTEGRATED
        for (unsigned i = 0; i < 6; ++i) {
            uint8_t kc = cur.keycode[i];
            if (kc && !find_key_in_report(&s->prev, kc)) {
                log_line("[KBD] PRESS %-10s", hid_key_name(kc));
                log_modifiers(cur.modifier);
            }
        }
        for (unsigned i = 0; i < 6; ++i) {
            uint8_t kc = s->prev.keycode[i];
            if (kc && !find_key_in_report(&cur, kc))
                log_line("[KBD] UP    %-10s", hid_key_name(kc));
        }
        log_modifier_diff(s->prev.modifier, cur.modifier);
#endif
        s->prev = cur;
        publish_keyboard();
    } else if (s->kind == KIND_MOUSE) {
        /* Boot mouse minimum is buttons, X, Y. Optional wheel may follow. */
        if (len < 3u) {
            usb_host_diag.bad_lengths++;
            if (!s->len_warned) log_line("[HID] short mouse report %u", len);
            s->len_warned = true;
        } else {
            s->seen_report = true;
            ++usb_host_diag.mouse_reports;
            s->mouse_buttons = report[0];
            const int8_t x = (int8_t)report[1], y = (int8_t)report[2];
            const int8_t wheel = len >= 4u ? (int8_t)report[3] : 0;
            publish_mouse(s, x, y, wheel);
            log_line("[MOUSE] dev=%u iface=%u buttons=%02X x=%d y=%d wheel=%d",
                     dev_addr, instance, report[0], x, y, wheel);
        }
    } else {
        f310_report_t g;
        if (!f310_decode(report, len, &g)) {
            usb_host_diag.bad_lengths++;
            if (!s->len_warned) log_line("[F310] unexpected report length %u", len);
            s->len_warned = true;
            goto rearm;
        }
        ++usb_host_diag.gamepad_reports;
        s->seen_report = true;
        s->gamepad = g;
        publish_gamepad();
        log_line("[F310] dev=%u PDL=%u,%u,%u,%u hat=%u buttons=%03X LB=%u RB=%u",
                 dev_addr, g.rx, g.ry, g.x, g.y, g.hat, (unsigned)g.buttons,
                 (unsigned)!!(g.buttons & 0x10), (unsigned)!!(g.buttons & 0x20));
    }
rearm:
    request_poll(s);
}

/* Observe native host and endpoint state (read-only unless the explicit recovery probe is enabled).
 * The LED still reflects the original five test stages. */
static void diagnostic_task(void)
{
    static uint32_t last_ms;
    uint32_t now = now_ms();
    if (now - last_ms < 2000u) return;
    last_ms = now;
    usb_host_diag.usb_frame = usb_hw->sof_rd;
    usb_host_diag.usb_sie_status = usb_hw->sie_status;
    usb_host_diag.usb_int_ep_ctrl = usb_hw->int_ep_ctrl;
    usb_host_diag.usb_buf_status = usb_hw->buf_status;
    usb_host_diag.usb_intr = usb_hw->intr;
#ifdef RETRO_USB_HOST_STACK_TRACE
    if (usb_host_diag.initialized) {
        const uint8_t hub_addr = CFG_TUH_DEVICE_MAX + 1;
        uint16_t vid = 0, pid = 0;
        bool identified = tuh_vid_pid_get(hub_addr, &vid, &pid);
        bool usb_configured = tuh_mounted(hub_addr);
        log_line("[HUB] addr=%u identified=%u VID:%04X PID:%04X usb_configured=%u",
                 hub_addr, (unsigned)identified, vid, pid, (unsigned)usb_configured);
    }
    log_line("[USB] stage=%lu root=%lu attach=%lu detach=%lu devices=%lu HID mounts=%lu",
             (unsigned long)usb_host_diag.stage, (unsigned long)usb_host_diag.attached,
             (unsigned long)usb_host_diag.attach_count, (unsigned long)usb_host_diag.detach_count,
             (unsigned long)usb_host_diag.active_devices, (unsigned long)usb_host_diag.hid_mounts);
    log_line("[REG] SIE=%08lX INT_EP=%08lX BUF=%08lX INTR=%08lX frame=%lu",
             (unsigned long)usb_host_diag.usb_sie_status,
             (unsigned long)usb_host_diag.usb_int_ep_ctrl,
             (unsigned long)usb_host_diag.usb_buf_status,
             (unsigned long)usb_host_diag.usb_intr,
             (unsigned long)usb_host_diag.usb_frame);
    if (usb_host_diag.active_gamepads) trace_interrupt_endpoints("periodic");
#ifdef RETRO_USB_HOST_F310_RECOVERY
    f310_recovery_probe();
#endif
    log_line("[TRACE] dropped=%lu truncated=%lu IRQ-skipped=%lu app-dropped=%lu",
             (unsigned long)usb_host_diag.trace_dropped_fragments,
             (unsigned long)usb_host_diag.trace_truncated_fragments,
             (unsigned long)usb_host_diag.trace_irq_skipped,
             (unsigned long)usb_host_diag.dropped_lines);
#endif
    for (unsigned i = 0; i < HID_STATE_MAX; ++i) {
        hid_slot_t *s = &slots[i];
        if (!s->valid || !s->configured) continue;
        bool ready = tuh_hid_receive_ready(s->dev_addr, s->instance);
        #ifdef USB_HOST_TASK_DIAGNOSTIC_LOGGING
        log_line("[POLL] dev=%u iface=%u ready=%u requests=%lu reports=%lu fails=%lu frame=%lu",
                 s->dev_addr, s->instance, (unsigned)ready,
                 (unsigned long)usb_host_diag.poll_requests,
                 (unsigned long)usb_host_diag.reports,
                 (unsigned long)usb_host_diag.poll_failures,
                 (unsigned long)usb_host_diag.usb_frame);
        #endif
        if (ready && !s->poll_pending) request_poll(s);
    }
}

static void led_task(void)
{
    static uint32_t seen_attach, attach_at, stage_at;
    static uint32_t previous_stage = UINT32_MAX;
    uint32_t now = now_ms();
    if (seen_attach != usb_host_diag.attach_count) {
        seen_attach = usb_host_diag.attach_count;
        attach_at = now;
        log_line("[USB] device attached");
    }
    usb_host_diag.attached = usb_host_diag.initialized && hcd_port_connect_status(0);
    uint32_t stage = USB_WAITING;
    if (!usb_host_diag.initialized) {
        stage = USB_ERROR;
    } else if (usb_host_diag.attached) {
        stage = (now - attach_at >= ENUM_TIMEOUT_MS) ? USB_ERROR : USB_ENUMERATING;
        for (unsigned i = 0; i < HID_STATE_MAX; ++i) {
            if (!slots[i].valid || !slots[i].configured) continue;
            if (slots[i].seen_report) { stage = USB_REPORT_RECEIVED; break; }
            stage = USB_HID_MOUNTED;
        }
    }
    if (previous_stage != stage) {
        previous_stage = stage;
        stage_at = now;
        usb_host_diag.stage = stage;
        log_line("[USB] stage=%u", (unsigned)stage);
    }
    uint32_t phase = now - stage_at;
    bool on = false;
    switch (stage) {
        case USB_WAITING: on = phase % 200u < 100u; break;
        case USB_ENUMERATING: on = phase % 2000u < 1800u; break;
        case USB_ERROR: on = phase % 2000u < 200u; break;
        case USB_HID_MOUNTED: on = phase % 2000u < 1000u; break;
        case USB_REPORT_RECEIVED: on = phase % 800u < 400u; break;
    }
    gpio_put(PICO_DEFAULT_LED_PIN, on);
}

#ifdef RETRO_USB_HOST_INTEGRATED
void usb_host_start(firmware_app_t *app)
{
    service = app;
    publish_gamepad();
    usb_host_diag.timer_dbgpause = timer_hw->dbgpause;
    tusb_rhport_init_t host_init = {.role = TUSB_ROLE_HOST, .speed = TUSB_SPEED_AUTO};
    usb_host_diag.initialized = tusb_init(0, &host_init);
}

void usb_host_task(void)
{
    ++usb_host_diag.loop_count;
    if (usb_host_diag.initialized) {
        tuh_task_ext(0, false);
        retry_pending_polls();
    }
    diagnostic_task();
    if (input_enabled()) led_task();
}
#else
int main(void)
{
    /* The SWD SRAM loader leaves core 1 halted. As in board_rp2040.c,
     * do not let the halted second core freeze the shared TIMER.
     * Preserve the core-0 debug-pause configuration. */
    hw_clear_bits(&timer_hw->dbgpause, TIMER_DBGPAUSE_DBG1_BITS);
    usb_host_diag.timer_dbgpause = timer_hw->dbgpause;

    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
    gpio_put(PICO_DEFAULT_LED_PIN, 0);
    uart_init(LOG_UART_ID, LOG_BAUD);
    gpio_set_function(LOG_TX_PIN, GPIO_FUNC_UART);
    gpio_set_function(LOG_RX_PIN, GPIO_FUNC_UART);
    log_line("QMTECH RP2040 native USB host test, UART0 GP16/GP17");
#ifdef RETRO_USB_HOST_STACK_TRACE
    log_line("[TRACE] TinyUSB level=%u hub=%u device_max=%u HID_max=%u",
             CFG_TUSB_DEBUG, CFG_TUH_HUB, CFG_TUH_DEVICE_MAX, CFG_TUH_HID);
#endif
    log_line("[TIMER] DBGPAUSE=0x%08lX (core1 pause cleared)", (unsigned long)usb_host_diag.timer_dbgpause);
    log_drain();

    /* Native USB controller root port 0, not PIO port 1.
     * SDK startup provides the 48 MHz USB clock. VBUS is external. */
    tusb_rhport_init_t host_init = {
        .role = TUSB_ROLE_HOST,
        .speed = TUSB_SPEED_AUTO
    };
    usb_host_diag.initialized = tusb_init(0, &host_init);
    publish_gamepad();
    log_line("[USB] native host init=%u", (unsigned)usb_host_diag.initialized);
    while (true) {
        usb_host_diag.loop_count++;
        if (usb_host_diag.initialized) {
            tuh_task_ext(0, false);
            retry_pending_polls();
        }
        led_task();
        diagnostic_task();
        log_drain();
        tight_loop_contents();
    }
}

#endif
