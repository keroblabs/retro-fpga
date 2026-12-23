#ifndef RETRO_USB_HOST_TUSB_CONFIG_H
#define RETRO_USB_HOST_TUSB_CONFIG_H

/* TinyUSB 0.18 as supplied by Pico SDK 2.2.0.
 * Native RP2040 root port 0, fixed host, direct HID devices or one external hub. */
#define CFG_TUSB_OS OPT_OS_PICO
#define CFG_TUD_ENABLED 0
#define CFG_TUH_ENABLED 1
#define CFG_TUSB_RHPORT0_MODE (OPT_MODE_HOST | OPT_MODE_FULL_SPEED)
#define CFG_TUH_MAX_SPEED OPT_MODE_FULL_SPEED
#define CFG_TUH_RPI_PIO_USB 0
#define CFG_TUH_HUB 1
#define CFG_TUH_DEVICE_MAX 4
#define CFG_TUH_HID 6
#define CFG_TUH_ENUMERATION_BUFSIZE 512
#define CFG_TUH_HID_EPIN_BUFSIZE 64
#define CFG_TUH_HID_EPOUT_BUFSIZE 64
#define CFG_TUH_MEM_ALIGN __attribute__((aligned(4)))
#ifdef RETRO_USB_HOST_F310_8BYTE
/* Application callback for a raw interrupt transfer on the HID endpoint. */
#ifndef CFG_TUH_API_EDPT_XFER
#define CFG_TUH_API_EDPT_XFER 1
#elif !CFG_TUH_API_EDPT_XFER
#error F310 eight-byte diagnostic requires CFG_TUH_API_EDPT_XFER
#endif
#endif

/* Diagnostic image only. TinyUSB emits partial lines through this callback;
 * do not route them to disabled Pico stdio or the integrated Ethernet UART. */
#ifdef RETRO_USB_HOST_STACK_TRACE
/* Pico SDK may supply CFG_TUSB_DEBUG on the compiler command line.
 * Deliberately override it for this diagnostic profile. */
#ifdef CFG_TUSB_DEBUG
#undef CFG_TUSB_DEBUG
#endif
#define CFG_TUSB_DEBUG 2
#define CFG_TUSB_DEBUG_PRINTF retro_usb_debug_printf
#endif

#endif
