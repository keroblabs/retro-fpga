/*
 * RP2040 USB Keyboard Host Test Firmware
 *
 * Based on the host_hid_to_device_cdc example from Pico-PIO-USB:
 *   https://github.com/sekigon-gonnoc/Pico-PIO-USB  (MIT License)
 *
 * Runs ONLY the TinyUSB host stack (bit-banged with PIO, driven by
 * Pico-PIO-USB): it listens for a HID keyboard/mouse and logs every event.
 * All output goes out UART0 on GP17 (TXD) / GP18 (RXD) at 115200 baud — hook
 * a USB-UART adapter to those pins; no USB device stack is compiled in.
 *
 * Core0: log drain loop — pops the TX ring and blocks on UART writes there,
 *        so host timing is never stalled by a slow terminal.
 * Core1: host stack (SOF timing is latency-critical, so it gets its own core)
 */

#include <stdio.h>
#include <stdarg.h>
#include <stdbool.h>
#include <string.h>

#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/uart.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"

#include "pio_usb.h"
#include "tusb.h"

// ---- optional visual feedback: define KBD_TEST_LED_PIN (e.g. 25 on Pico W) to enable.
// The LED lights while any key is physically held; the state change happens from
// report events only — nothing here may block (this core runs SOF-critical work).
#ifdef KBD_TEST_LED_PIN
static void led_init(void) { gpio_init(KBD_TEST_LED_PIN); gpio_set_dir(KBD_TEST_LED_PIN, GPIO_OUT); gpio_put(KBD_TEST_LED_PIN, 0); }
static void led_set(bool on) { gpio_put(KBD_TEST_LED_PIN, on ? 1 : 0); }
#else
#define led_init()  ((void)0)
#define led_set(on) ((void)(on))
#endif

//--------------------------------------------------------------------+
// Logging — UART0 console output (the USB device stack is gone).
//
// GP17 = TXD, GP18 = RXD at LOG_BAUD. log_line() runs on core1 and only
// queues into a small ring buffer; the drain loop on core0 performs the
// blocking uart_write_blocking(), so host timing is never stalled by a slow
// terminal. A simple spinlock (GCC atomics builtins, which lower to safe
// ldrex/strex loops on Cortex-M0+) guards the ring because writer and
// drainer live on different cores. Lines that don't fit are dropped in whole
// and counted — never written truncated mid-word.
//--------------------------------------------------------------------+
#define LOG_UART_ID   uart0      // change if your board's default UART differs
#define LOG_BAUD      115200u
#define LOG_TX_PIN    17u        // -> adapter RXD
#define LOG_RX_PIN    18u        // -> adapter TXD (this firmware only transmits)

#define LOG_RING_SIZE 1024u      // power of two; bytes buffered for the drain loop
#define LOG_CHUNK     128u       // stack scratch for the drain loop

#ifdef UART_FUNCSEL_NUM          // SDK >= 2.1 style pin-mux helper (RP2350-safe)
#define LOG_UART_SEL(pin) UART_FUNCSEL_NUM(uart0, (pin))
#else                            // older SDK: plain RP2040 GPIO function
#define LOG_UART_SEL(pin) GPIO_FUNC_UART
#endif

static char     log_ring[LOG_RING_SIZE];
static uint32_t log_head;        // writer side  (core1)
static uint32_t log_tail;        // drainer side (core0)
static uint32_t log_count;
static uint32_t log_dropped_lines;

// GCC atomics builtins work on Cortex-M0+ via the soft-lock fallback; the
// numeric memory-order codes match the standard __ATOMIC_* enum ordering.
static volatile int log_lock = 0;
#define LOG_LOCK()   do { while (__atomic_test_and_set(&log_lock, 2 /*acquire*/) != 0) {} } while (0)
#define LOG_UNLOCK() __atomic_clear(&log_lock, 3 /*release*/);

static void log_line(const char *fmt, ...)
{
  char buf[192];
  va_list ap;
  int n;
  va_start(ap, fmt);
  n = vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (n <= 0) return;

  uint32_t len = (uint32_t)n;   // a negative/oversized n just means "truncated"
  bool truncated = ((uint32_t)n >= sizeof(buf));
  if (truncated) len = sizeof(buf) - 4; // leave room for the marker

  LOG_LOCK();
  if (log_count + len > LOG_RING_SIZE) {
    log_dropped_lines++;        // whole-line drop policy, no partial writes
    LOG_UNLOCK();
    return;
  }
  for (uint32_t i = 0; i < len; i++)
    log_ring[(log_head + i) % LOG_RING_SIZE] = buf[i];
  if (truncated) {
    const char dots[] = "...";
    for (uint32_t i = 0; i < 3; i++)
      log_ring[(log_head + len + i) % LOG_RING_SIZE] = dots[i];
    len += 3;
  }
  log_head = (log_head + len) % LOG_RING_SIZE;
  log_count += len;
  LOG_UNLOCK();
}

// Core0 only: move ring contents to the UART. Blocking here is fine — it's
// off the host core.
static void log_drain(void)
{
  char chunk[LOG_CHUNK];
  for (;;) {
    uint32_t n;
    LOG_LOCK();
    if (log_count == 0) { LOG_UNLOCK(); break; }
    n = log_count < LOG_CHUNK ? log_count : LOG_CHUNK;
    for (uint32_t i = 0; i < n; i++) {
      chunk[i] = log_ring[log_tail];
      log_tail = (log_tail + 1) % LOG_RING_SIZE;
    }
    log_count -= n;
    LOG_UNLOCK();

    uart_write_blocking(LOG_UART_ID, (const uint8_t *)chunk, n);
  }

  // Report any drops that accumulated while the ring was busy.
  uint32_t dropped;
  LOG_LOCK();
  dropped = log_dropped_lines;
  log_dropped_lines = 0;
  LOG_UNLOCK();
  if (dropped) {
    char msg[48];
    int m = snprintf(msg, sizeof(msg), " (%u lines dropped)\r\n", dropped);
    if (m > 0)
      uart_write_blocking(LOG_UART_ID, (const uint8_t *)msg, (uint32_t)m);
  }
}

//--------------------------------------------------------------------+
// Best-effort HID key names (Page 0x01 usage ids).
// Anything not listed is printed as its raw hex code.
//--------------------------------------------------------------------+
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
    {0x4a,"HOME"},{0x4d,"END"},{0x4b,"PGUP"},{0x4c,"PGDN"},
    {0x4f,"RIGHT"},{0x50,"LEFT"},{0x51,"DOWN"},{0x52,"UP"},
    /* function keys F1..F12 */
    {0x3a,"F1"},{0x3b,"F2"},{0x3c,"F3"},{0x3d,"F4"},{0x3e,"F5"},{0x3f,"F6"},
    {0x40,"F7"},{0x41,"F8"},{0x42,"F9"},{0x43,"F10"},{0x44,"F11"},{0x45,"F12"},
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

// ---------------------------------------------------------------------------
// Per-(device, interface) host state. A single global "previous report" was
// wrong for multi-keyboard setups: every interface now keeps its own press/
// release baseline, bad-length warning flag and polling-retry state. Slots are
// only ever touched from core1 (host task context), so they need no locking.
// ---------------------------------------------------------------------------
#define HID_STATE_MAX 8u

typedef struct {
  bool     valid;        // slot is in use by a mounted device
  uint8_t  dev_addr, instance;
  bool     poll_pending; // last tuh_hid_receive_report() failed; host loop retries
  bool     len_warned;   // "unexpected report length" already logged for this iface
  hid_keyboard_report_t prev;
} hid_slot_t;

static hid_slot_t slots[HID_STATE_MAX];

static hid_slot_t *slot_find(uint8_t dev_addr, uint8_t instance)
{
  for (uint8_t i = 0; i < HID_STATE_MAX; i++)
    if (slots[i].valid && slots[i].dev_addr == dev_addr && slots[i].instance == instance)
      return &slots[i];
  return NULL;
}

// Reset/claim the slot for a freshly mounted interface. NULL if the table is full.
static hid_slot_t *slot_claim(uint8_t dev_addr, uint8_t instance)
{
  for (uint8_t i = 0; i < HID_STATE_MAX; i++) {
    hid_slot_t *s = &slots[i];
    if (!s->valid) {
      s->valid = true;
      s->dev_addr = dev_addr;
      s->instance = instance;
      return s;
    }
  }
  return NULL;
}

static void slot_release(uint8_t dev_addr, uint8_t instance)
{
  hid_slot_t *s = slot_find(dev_addr, instance);
  if (s) s->valid = false;
}

// Log modifier press AND release events by diffing the bitmap against the
// previous report (modifier-only changes never used to surface at all).
static void log_modifier_diff(uint8_t prev_mods, uint8_t cur_mods)
{
  for (int b = 0; b < 8; b++) {
    uint8_t bit = (uint8_t)(1u << b);
    if ((cur_mods & bit) && !(prev_mods & bit))
      log_line("[MOD] PRESS %s", modifier_names[b]);
    else if (!(cur_mods & bit) && (prev_mods & bit))
      log_line("[MOD] UP    %s", modifier_names[b]);
  }
}

//--------------------------------------------------------------------+
// Host callbacks (execute on core1 inside the host task)
//--------------------------------------------------------------------+

// Invoked when a device with an HID interface is mounted
void tuh_hid_mount_cb(uint8_t dev_addr, uint8_t instance,
                      uint8_t const *desc_report, uint16_t desc_len)
{
  (void)desc_report; (void)desc_len;

  const char *protocol_str[] = { "None", "Keyboard", "Mouse" };
  uint8_t const itf_protocol = tuh_hid_interface_protocol(dev_addr, instance);

  uint16_t vid = 0, pid = 0;
  tuh_vid_pid_get(dev_addr, &vid, &pid);

  log_line("[HID] mounted: dev=%u iface=%u VID:%04X PID:%04X protocol=%s",
           dev_addr, instance, vid, pid,
           itf_protocol < 3 ? protocol_str[itf_protocol] : "?");

  hid_slot_t *slot = slot_claim(dev_addr, instance);
  if (!slot) {
    log_line("[HID] error: state table full (max %u interfaces), ignoring", HID_STATE_MAX);
    return;
  }
  slot->len_warned = false;
  memset(&slot->prev, 0, sizeof(slot->prev));

  // Only poll interfaces that actually speak keyboard/mouse reports.
  if (itf_protocol == HID_ITF_PROTOCOL_KEYBOARD || itf_protocol == HID_ITF_PROTOCOL_MOUSE) {
    log_line("            -> %s interface detected, starting report polling",
             itf_protocol == HID_ITF_PROTOCOL_KEYBOARD ? "keyboard" : "mouse");
    if (!tuh_hid_receive_report(dev_addr, instance)) {
      slot->poll_pending = true;
      log_line("[HID] error: cannot request first report (dev=%u iface=%u), will retry", dev_addr, instance);
    }
  } else {
    log_line("            -> not a keyboard/mouse interface, ignoring");
  }
}

// Invoked when a device with an HID interface is unmounted
void tuh_hid_umount_cb(uint8_t dev_addr, uint8_t instance)
{
  slot_release(dev_addr, instance);
  log_line("[HID] unmounted: dev=%u iface=%u", dev_addr, instance);
}

static inline bool find_key_in_report(const hid_keyboard_report_t *report, uint8_t keycode)
{
  for (uint8_t i = 0; i < 6; i++)
    if (report->keycode[i] == keycode) return true;
  return false;
}

// Invoked when an HID report arrived. Keyboard -> press/release diffing,
// mouse -> simple button/xy/wheel printout. Always re-arms the next poll.
void tuh_hid_report_received_cb(uint8_t dev_addr, uint8_t instance,
                                uint8_t const *report, uint16_t len)
{
  hid_slot_t *slot = slot_find(dev_addr, instance);
  if (!slot) return; // device raced ahead of its unmount callback

  uint8_t const itf_protocol = tuh_hid_interface_protocol(dev_addr, instance);

  switch (itf_protocol) {

    case HID_ITF_PROTOCOL_KEYBOARD: {
      if (len != sizeof(hid_keyboard_report_t)) {
        if (!slot->len_warned) {
          slot->len_warned = true;
          log_line("[HID] unexpected keyboard report length %u (expected %u)", len,
                   (unsigned)sizeof(hid_keyboard_report_t));
        }
        break; // baseline untouched; re-arm below as usual
      }
      const hid_keyboard_report_t *cur = (const hid_keyboard_report_t *)report;

      // presses: keys in cur that were not held before
      for (uint8_t i = 0; i < 6; i++) {
        uint8_t kc = cur->keycode[i];
        if (!kc) continue;
        if (find_key_in_report(&slot->prev, kc)) continue; // still held
        log_line("[KBD] PRESS %-10s", hid_key_name(kc));
        log_modifiers(cur->modifier);
      }
      // releases: keys that were in prev but not in cur
      for (uint8_t i = 0; i < 6; i++) {
        uint8_t kc = slot->prev.keycode[i];
        if (!kc) continue;
        if (!find_key_in_report(cur, kc))
          log_line("[KBD] UP    %-10s", hid_key_name(kc));
      }
      // modifier-only events: diff the bitmap against the previous report
      log_modifier_diff(slot->prev.modifier, cur->modifier);

      // LED reflects "a key is currently held" — event-driven, no timers here.
      bool held = cur->modifier != 0;
      for (uint8_t i = 0; i < 6 && !held; i++) if (cur->keycode[i] != 0) held = true;
      led_set(held);

      slot->prev = *cur;
      break;
    }

    case HID_ITF_PROTOCOL_MOUSE: {
      if (len != sizeof(hid_mouse_report_t)) {
        if (!slot->len_warned) {
          slot->len_warned = true;
          log_line("[HID] unexpected mouse report length %u (expected %u)", len,
                   (unsigned)sizeof(hid_mouse_report_t));
        }
        break;
      }
      const hid_mouse_report_t *m = (const hid_mouse_report_t *)report;
      char btn[4] = "----";
      if (m->buttons & MOUSE_BUTTON_LEFT)   btn[0] = 'L';
      if (m->buttons & MOUSE_BUTTON_MIDDLE) btn[1] = 'M';
      if (m->buttons & MOUSE_BUTTON_RIGHT)  btn[2] = 'R';
      log_line("[MOUSE] %s x=%d y=%d wheel=%d", btn, m->x, m->y, m->wheel);
      break;
    }

    default:
      break; // unknown protocol: nothing to print
  }

  if (!tuh_hid_receive_report(dev_addr, instance)) {
    if (!slot->poll_pending) {
      slot->poll_pending = true;
      log_line("[HID] report request failed (dev=%u iface=%u), will retry", dev_addr, instance);
    }
  }
}

// Core1 host-loop helper: re-arm polling for interfaces whose last receive
// request failed. Repeated failures stay silent (the first one was already
// logged); recovery is reported once.
static void retry_pending_polls(void)
{
  for (uint8_t i = 0; i < HID_STATE_MAX; i++) {
    hid_slot_t *s = &slots[i];
    if (!s->valid || !s->poll_pending) continue;
    if (tuh_hid_receive_report(s->dev_addr, s->instance)) {
      s->poll_pending = false;
      log_line("[HID] report polling resumed (dev=%u iface=%u)", s->dev_addr, s->instance);
    }
  }
}

//--------------------------------------------------------------------+
// Core1: USB host stack (bit-banged PIO port = roothub port 1) plus the
// polling-retry helper. Logging goes through the UART ring consumed by
// core0, so nothing here ever blocks on the terminal.
//--------------------------------------------------------------------+
void core1_main(void)
{
  sleep_ms(10);

  // Pass the PIO pin configuration to the TinyUSB host stack.
  // Must be called before tuh_init(). Edit pio_usb_configuration.h or build a
  // custom pio_usb_configuration_t if you want different D+/D- pins.
  pio_usb_configuration_t pio_cfg = PIO_USB_DEFAULT_CONFIG;
  tuh_configure(1, TUH_CFGID_RPI_PIO_USB_CONFIGURATION, &pio_cfg);

  // SOF interrupts for the host stack must run on core1
  tuh_init(1);

  log_line("");
  log_line("==========================================");
  log_line(" PIO USB keyboard host test ready ");
  log_line(" waiting for keyboard on PIO host port... ");
  log_line("==========================================");

  while (true) {
    retry_pending_polls();
    tuh_task(); // TinyUSB host task
  }
}

//--------------------------------------------------------------------+
// Core0: UART log drain (the USB device stack no longer exists)
//--------------------------------------------------------------------+
int main(void)
{
  // 125 MHz is not suitable for PIO bit-banging; sys clock must be a multiple of 12 MHz.
  set_sys_clock_khz(120000, true);

  sleep_ms(10);

  // UART0 log console on GP17 (TXD) / GP18 (RXD). Set the pin mux *before*
  // uart_init(), as recommended by hardware/uart.h.
  gpio_set_function(LOG_TX_PIN, LOG_UART_SEL(LOG_TX_PIN));
  gpio_set_function(LOG_RX_PIN, LOG_UART_SEL(LOG_RX_PIN));
  uart_init(LOG_UART_ID, LOG_BAUD);

  led_init();

  multicore_reset_core1();
  multicore_launch_core1(core1_main);

  // There is no USB device stack anymore: core0 exists to pump the log ring
  // into the UART. Blocking writes happen here only; the SOF-critical host
  // loop keeps running on core1.
  while (true) {
    log_drain();
    sleep_ms(1); // ring is usually empty; avoid busy-spinning when idle
  }
}
