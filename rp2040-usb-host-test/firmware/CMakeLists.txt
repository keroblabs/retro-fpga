# RP2040 USB Keyboard Host Test - firmware target
#
# Mirrors Pico-PIO-USB's host_hid_to_device_cdc example:
#  * TinyUSB device stack on the native port (CDC console out)
#  * TinyUSB host stack driven by Pico-PIO-USB's PIO bit-banged HCD on roothub port 1

set(target_name keyboard_host_test)
add_executable(${target_name})

target_sources(${target_name} PRIVATE
    keyboard_host.c
    usb_descriptors.c
    # TinyUSB portable drivers for the PIO USB hardware (tinyusb master has these)
    ${PICO_TINYUSB_PATH}/src/portable/raspberrypi/pio_usb/dcd_pio_usb.c
    ${PICO_TINYUSB_PATH}/src/portable/raspberrypi/pio_usb/hcd_pio_usb.c
)

# needed so tinyusb can find tusb_config.h
target_include_directories(${target_name} PRIVATE ${CMAKE_CURRENT_LIST_DIR})

# use TinyUSB's implementation of the PIO USB stack
target_compile_definitions(${target_name} PRIVATE PIO_USB_USE_TINYUSB)

target_link_libraries(${target_name} PRIVATE pico_stdlib pico_pio_usb tinyusb_device tinyusb_host)
pico_add_extra_outputs(${target_name})

# print memory usage, enable all warnings
target_link_options(${target_name} PRIVATE -Xlinker --print-memory-usage)
target_compile_options(${target_name} PRIVATE -Wall -Wextra)
