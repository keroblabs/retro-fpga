# RP2040 USB Keyboard Host Test - firmware target
#
# Based on Pico-PIO-USB's host_hid_to_device_cdc example, minus the device
# stack: all console output goes out UART0 (GP17 TXD / GP18 RXD) instead of a
# CDC port. The host side stays TinyUSB HCD + Pico-PIO-USB PIO bit-banging.

set(target_name keyboard_host_test)
add_executable(${target_name})

target_sources(${target_name} PRIVATE
    keyboard_host.c
    # TinyUSB portable drivers for the PIO USB hardware (tinyusb master has these)
    ${PICO_TINYUSB_PATH}/src/portable/raspberrypi/pio_usb/dcd_pio_usb.c
    ${PICO_TINYUSB_PATH}/src/portable/raspberrypi/pio_usb/hcd_pio_usb.c
)

# needed so tinyusb can find tusb_config.h
target_include_directories(${target_name} PRIVATE ${CMAKE_CURRENT_LIST_DIR})

# use TinyUSB's implementation of the PIO USB stack
target_compile_definitions(${target_name} PRIVATE PIO_USB_USE_TINYUSB)

target_link_libraries(${target_name} PRIVATE pico_stdlib pico_pio_usb tinyusb_host)
pico_add_extra_outputs(${target_name})

# print memory usage, enable all warnings
target_link_options(${target_name} PRIVATE -Xlinker --print-memory-usage)
target_compile_options(${target_name} PRIVATE -Wall -Wextra)
