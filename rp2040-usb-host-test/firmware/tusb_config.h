/*
 * TinyUSB configuration for the PIO keyboard host test.
 * Based on Pico-PIO-USB examples/host_hid_to_device_cdc/tusb_config.h (MIT).
 */

#ifndef _TUSB_CONFIG_H_
#define _TUSB_CONFIG_H_

#ifdef __cplusplus
 extern "C" {
#endif

//--------------------------------------------------------------------
// COMMON CONFIGURATION
//--------------------------------------------------------------------

#define CFG_TUSB_OS               OPT_OS_PICO

// Device stack disabled - output goes out UART0 (GP17 TXD / GP18 RXD),
// not over a CDC console on the native USB port.
#define CFG_TUD_ENABLED     0

// Host stack bit-banged with PIO (Pico-PIO-USB) on roothub port 1
#define CFG_TUH_ENABLED     1
#define CFG_TUH_RPI_PIO_USB 1

#ifndef CFG_TUSB_MEM_SECTION
#define CFG_TUSB_MEM_SECTION
#endif

#ifndef CFG_TUSB_MEM_ALIGN
#define CFG_TUSB_MEM_ALIGN          __attribute__ ((aligned(4)))
#endif

//--------------------------------------------------------------------+
// DEVICE CONFIGURATION
// Intentionally empty: CFG_TUD_ENABLED is 0 above (no USB device stack).
//--------------------------------------------------------------------+

//--------------------------------------------------------------------+
// HOST CONFIGURATION
//--------------------------------------------------------------------+

// Size of buffer to hold descriptors and other data used for enumeration
#define CFG_TUH_ENUMERATION_BUFSIZE 256

#define CFG_TUH_HUB                 1
// max device support (excluding hub device)
#define CFG_TUH_DEVICE_MAX          (CFG_TUH_HUB ? 4 : 1) // hub typically has 4 ports

#define CFG_TUH_HID                  4
#define CFG_TUH_HID_EPIN_BUFSIZE    64
#define CFG_TUH_HID_EPOUT_BUFSIZE   64

#ifdef __cplusplus
 }
#endif

#endif /* _TUSB_CONFIG_H_ */
