/*
 * RP2040 USB Keyboard Host Test Firmware
 *
 * Based on the host_hid_to_device_cdc example from Pico-PIO-USB:
 *   https://github.com/sekigon-gonnoc/Pico-PIO-USB  (MIT License)
 *
 * Runs BOTH stacks concurrently:
 *   - Device stack (native USB port, TinyUSB): reports go out over CDC serial.
 *   - Host stack  (bit-banged with PIO, TinyUSB HCD + Pico-PIO-USB):
 *     listens for a HID keyboard/mouse and logs every event.
 *
 * Core0: device stack + output flush loop
 * Core1: host stack (SOF timing is latency-critical, so it gets its own core)
 */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>

#include "hardware/clocks.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"

#include "pio_usb.h"
#include "tusb.h"

// ---- optional visual feedback: define KBD_TEST_LED_PIN (e.g. 25 on Pico W) to enable
#ifdef KBD_TEST_LED_PIN
#include "hardware/gpio.h"
static void led_init(void)  { gpio_init(KBD_TEST_LED_PIN); gpio_set_dir(KBD_TEST_LED_PIN, GPIO_OUT); gpio_put(KBD_TEST_LED_PIN, 0); }
static void led_flash(void) { gpio_put(KBD_TEST_LED_PIN, 1); sleep_ms(30); gpio_put(KBD_TEST_LED_PIN, 0); }
#else
#define led_init()   ((void)0)
#define led_flash()  ((void)0)
#endif

//--------------------------------------------------------------------+
// Output helpers (everything goes out over the native USB CDC port)
//--------------------------------------------------------------------+
static void log_line(const char *fmt, ...)
{
  char buf[192];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (n > 0) {
    tud_cdc_write(buf, (uint32_t)n);
    tud_cdc_write_flush();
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

static const char *const modifier_names[8] =
  {"LGUI","LALT","LSFT","LCTL","RGUI","RALT","RSFT","RCTL"};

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

// Previous keyboard report for press/release diffing (host side, core1 only)
static hid_keyboard_report_t prev_report;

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

  if (itf_protocol == HID_ITF_PROTOCOL_KEYBOARD) {
    memset((void*)&prev_report, 0, sizeof(prev_report));
    log_line("            -> keyboard detected, starting report polling");
  } else {
    log_line("            -> not a keyboard/mouse interface, ignoring");
  }

  if (!tuh_hid_receive_report(dev_addr, instance)) {
    log_line("[HID] error: cannot request first report (dev=%u iface=%u)", dev_addr, instance);
  }
}

// Invoked when a device with an HID interface is unmounted
void tuh_hid_umount_cb(uint8_t dev_addr, uint8_t instance)
{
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
  (void)len;
  uint8_t const itf_protocol = tuh_hid_interface_protocol(dev_addr, instance);

  switch (itf_protocol) {

    case HID_ITF_PROTOCOL_KEYBOARD: {
      const hid_keyboard_report_t *cur = (const hid_keyboard_report_t *)report;

      // presses: keys in cur that were not held before
      for (uint8_t i = 0; i < 6; i++) {
        uint8_t kc = cur->keycode[i];
        if (!kc) continue;
        if (find_key_in_report(&prev_report, kc)) continue; // still held
        log_line("[KBD] PRESS %-10s", hid_key_name(kc));
        log_modifiers(cur->modifier);
      }
      // releases: keys that were in prev but not in cur
      for (uint8_t i = 0; i < 6; i++) {
        uint8_t kc = prev_report.keycode[i];
        if (!kc) continue;
        if (!find_key_in_report(cur, kc))
          log_line("[KBD] UP    %-10s", hid_key_name(kc));
      }
      prev_report = *cur;
      break;
    }

    case HID_ITF_PROTOCOL_MOUSE: {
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
    log_line("[HID] error: cannot re-request report (dev=%u iface=%u)", dev_addr, instance);
  }
}

//--------------------------------------------------------------------+
// Core1: USB host stack (bit-banged PIO port = roothub port 1)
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
    tuh_task(); // TinyUSB host task
  }
}

//--------------------------------------------------------------------+
// Core0: device stack (native USB CDC output)
//--------------------------------------------------------------------+
int main(void)
{
  // 125 MHz is not suitable for PIO bit-banging; sys clock must be a multiple of 12 MHz.
  set_sys_clock_khz(120000, true);

  sleep_ms(10);
  led_init();

  multicore_reset_core1();
  multicore_launch_core1(core1_main);

  // Device stack on native USB (serial console)
  tud_init(0);

  while (true) {
    tud_task(); // TinyUSB device task
    tud_cdc_write_flush();
  }
}
