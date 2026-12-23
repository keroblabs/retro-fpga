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
/* Register subset from Pico SDK 2.2.0. This models the probe's software
 * sequencing, not the RP2040 SIE or USB wire protocol. */
#define USB_SIE_CTRL_EP0_INT_1BUF_BITS (1u << 29)
#define USB_SIE_CTRL_PULLDOWN_EN_BITS (1u << 15)
#define USB_SIE_CTRL_KEEP_ALIVE_EN_BITS (1u << 10)
#define USB_SIE_CTRL_SOF_EN_BITS (1u << 9)
#define USB_SIE_CTRL_SOF_SYNC_BITS (1u << 8)
#define USB_SIE_CTRL_PREAMBLE_EN_BITS (1u << 6)
#define USB_SIE_CTRL_STOP_TRANS_BITS (1u << 4)
#define USB_SIE_CTRL_RECEIVE_DATA_BITS (1u << 3)
#define USB_SIE_CTRL_SEND_DATA_BITS (1u << 2)
#define USB_SIE_CTRL_SEND_SETUP_BITS (1u << 1)
#define USB_SIE_CTRL_START_TRANS_BITS 1u
#define USB_SIE_STATUS_DATA_SEQ_ERROR_BITS (1u << 31)
#define USB_SIE_STATUS_ACK_REC_BITS (1u << 30)
#define USB_SIE_STATUS_STALL_REC_BITS (1u << 29)
#define USB_SIE_STATUS_NAK_REC_BITS (1u << 28)
#define USB_SIE_STATUS_RX_TIMEOUT_BITS (1u << 27)
#define USB_SIE_STATUS_RX_OVERFLOW_BITS (1u << 26)
#define USB_SIE_STATUS_BIT_STUFF_ERROR_BITS (1u << 25)
#define USB_SIE_STATUS_CRC_ERROR_BITS (1u << 24)
#define USB_SIE_STATUS_TRANS_COMPLETE_BITS (1u << 18)
#define USB_SIE_STATUS_SPEED_BITS (3u << 8)
#define USB_INTS_HOST_CONN_DIS_BITS 1u
#define USB_ADDR_ENDP_ENDPOINT_LSB 16u
#define USB_BUF_CTRL_FULL 0x8000u
#define USB_BUF_CTRL_LAST 0x4000u
#define USB_BUF_CTRL_DATA0_PID 0u
#define USB_BUF_CTRL_DATA1_PID 0x2000u
#define USB_BUF_CTRL_SEL 0x1000u
#define USB_BUF_CTRL_AVAIL 0x0400u
#define EP_CTRL_ENABLE_BITS (1u << 31)
#define EP_CTRL_INTERRUPT_PER_BUFFER (1u << 29)
#define EP_CTRL_BUFFER_TYPE_LSB 26u
#define TUSB_XFER_INTERRUPT 3u
#define USBCTRL_IRQ 5u
typedef struct {
    uint32_t sof_rd, sie_status, int_ep_ctrl, buf_status, intr;
    uint32_t dev_addr_ctrl, sie_ctrl, ints;
} test_usb_t;
typedef struct {
    uint32_t epx_ctrl, epx_buf_ctrl;
    uint8_t padding[0x180u - 8u], epx_data[64];
} usb_host_dpram_t;
static usb_host_dpram_t test_dpram;
static usb_host_dpram_t *const usbh_dpram = &test_dpram;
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

/* Default scripted first packet: mismatch, as observed on the F310.
 * A successful data transfer, timeout, CRC error or disconnect may be
 * scripted for each of the (at most two) private transactions. */
enum epx_result { EPX_MISMATCH, EPX_DATA, EPX_TIMEOUT, EPX_CRC, EPX_DISCONNECT };
static enum epx_result epx_results[2];
static bool usb_irq_enabled = true, epx_running, epx_unsafe;
static unsigned epx_transactions;
static uint32_t epx_pid[2], epx_addr[2];
static unsigned epx_index;
static uint64_t get_absolute_time(void)
{
    if (test_usb.sie_ctrl & USB_SIE_CTRL_START_TRANS_BITS) {
        test_usb.sie_ctrl &= ~USB_SIE_CTRL_START_TRANS_BITS;
        epx_unsafe |= usb_irq_enabled || !!test_usb.int_ep_ctrl ||
                      !(test_dpram.epx_buf_ctrl & USB_BUF_CTRL_AVAIL) ||
                      ((test_dpram.epx_buf_ctrl & 0x3ffu) != 64u);
        unsigned i = epx_index++ % 2u;
        ++epx_transactions;
        epx_pid[i] = test_dpram.epx_buf_ctrl & USB_BUF_CTRL_DATA1_PID;
        epx_addr[i] = test_usb.dev_addr_ctrl;
        switch (epx_results[i]) {
        case EPX_MISMATCH: test_usb.sie_status |= USB_SIE_STATUS_DATA_SEQ_ERROR_BITS; break;
        case EPX_DATA:
            test_usb.buf_status |= 1u;
            test_usb.sie_status |= USB_SIE_STATUS_TRANS_COMPLETE_BITS;
            test_dpram.epx_buf_ctrl = USB_BUF_CTRL_FULL | 8u;
            break;
        case EPX_TIMEOUT: epx_running = true; break;
        case EPX_CRC: test_usb.sie_status |= USB_SIE_STATUS_CRC_ERROR_BITS; break;
        case EPX_DISCONNECT:
            root_connected = false;
            test_usb.sie_status &= ~USB_SIE_STATUS_SPEED_BITS;
            test_usb.ints |= USB_INTS_HOST_CONN_DIS_BITS;
            break;
        }
    }
    if (epx_running) mock_us += 1000u;
    return mock_us;
}
static bool irq_is_enabled(unsigned irq) { (void)irq; return usb_irq_enabled; }
static void hcd_int_disable(uint8_t port) { (void)port; usb_irq_enabled = false; }
static void hcd_int_enable(uint8_t port) { (void)port; usb_irq_enabled = true; }
static void hw_clear_bits(uint32_t *reg, uint32_t bits) { *reg &= ~bits; }
static void busy_wait_at_least_cycles(unsigned cycles)
{
    (void)cycles;
    if (test_usb.sie_ctrl & USB_SIE_CTRL_STOP_TRANS_BITS) {
        test_usb.sie_ctrl &= ~USB_SIE_CTRL_STOP_TRANS_BITS;
        epx_running = false;
    }
}
static uint32_t to_ms_since_boot(uint64_t t) { return (uint32_t)(t / 1000); }
static uint64_t time_us_64(void) { return mock_us; }
static void busy_wait_ms(uint32_t ms) { mock_us += 1000u * ms; }
static void gpio_put(unsigned pin, bool level) { (void)pin; (void)level; }
static bool hcd_port_connect_status(uint8_t port)
{
    (void)port;
    if (root_connected) test_usb.sie_status |= 2u << 8;
    else test_usb.sie_status &= ~USB_SIE_STATUS_SPEED_BITS;
    return root_connected;
}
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
