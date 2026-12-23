#ifndef RETRO_USB_HOST_MOCK_H
#define RETRO_USB_HOST_MOCK_H

// Native callback tests use the actual production host application, replacing
// only TinyUSB/hardware calls. Not an emulation of TinyUSB enumeration or USB.
#include <stdbool.h>
#include <stdint.h>
#include "tusb_config.h"

enum {
    HID_ITF_PROTOCOL_NONE, HID_ITF_PROTOCOL_KEYBOARD, HID_ITF_PROTOCOL_MOUSE,
    HCD_EVENT_DEVICE_ATTACH = 10, HCD_EVENT_DEVICE_REMOVE,
    PICO_DEFAULT_LED_PIN = 25, TUSB_ROLE_HOST = 1, TUSB_SPEED_AUTO = 0,
};
typedef struct { uint8_t modifier, reserved, keycode[6]; } hid_keyboard_report_t;
typedef struct { int role, speed; } tusb_rhport_init_t;
typedef struct { uint32_t dbgpause; } test_timer_t;
typedef struct { uint32_t sof_rd, sie_status, int_ep_ctrl, buf_status, intr; } test_usb_t;
static test_timer_t test_timer;
static test_usb_t test_usb;
static test_timer_t *const timer_hw = &test_timer;
static test_usb_t *const usb_hw = &test_usb;

static uint64_t mock_us;
static bool root_connected;
static uint8_t protocol[CFG_TUH_DEVICE_MAX + 1][CFG_TUH_HID];
static uint16_t vids[CFG_TUH_DEVICE_MAX + 1], pids[CFG_TUH_DEVICE_MAX + 1];
static unsigned polls[CFG_TUH_DEVICE_MAX + 1][CFG_TUH_HID];
static bool fail_poll[CFG_TUH_DEVICE_MAX + 1][CFG_TUH_HID];

static uint64_t get_absolute_time(void) { return mock_us; }
static uint32_t to_ms_since_boot(uint64_t t) { return (uint32_t)(t / 1000); }
static uint64_t time_us_64(void) { return mock_us; }
static void busy_wait_ms(uint32_t ms) { mock_us += 1000u * ms; }
static void gpio_put(unsigned pin, bool level) { (void)pin; (void)level; }
static bool hcd_port_connect_status(uint8_t port) { (void)port; return root_connected; }
static bool tusb_init(uint8_t port, const tusb_rhport_init_t *init)
{ (void)port; (void)init; return true; }
static void tuh_task_ext(uint32_t timeout, bool in_isr) { (void)timeout; (void)in_isr; }
static bool tuh_hid_receive_report(uint8_t dev, uint8_t instance)
{
    ++polls[dev][instance];
    return !fail_poll[dev][instance];
}
static bool tuh_hid_receive_ready(uint8_t dev, uint8_t instance)
{ (void)dev; (void)instance; return false; }
static uint8_t tuh_hid_interface_protocol(uint8_t dev, uint8_t instance)
{ return protocol[dev][instance]; }
static bool tuh_vid_pid_get(uint8_t dev, uint16_t *vid, uint16_t *pid)
{ *vid = vids[dev]; *pid = pids[dev]; return true; }

#endif
