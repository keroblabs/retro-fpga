# RP2040 USB Keyboard Host Test - top level
#
# Expects:
#   PICO_SDK_PATH env var pointing at your pico-sdk checkout (build.sh does this),
#   deps/Pico-PIO-USB present (build.sh clones it).

cmake_minimum_required(VERSION 3.13)

if(NOT DEFINED ENV{PICO_SDK_PATH})
  message(FATAL_ERROR "Set PICO_SDK_PATH to your pico-sdk checkout first (run build.sh or 'export PICO_SDK_PATH=...')")
endif()
include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(rp2040_usb_host_test C CXX ASM)

if(NOT DEFINED PICO_BOARD)
  set(PICO_BOARD "pico" CACHE STRING "Board type: pico (RP2040) or pico2 (RP2350)")
endif()

pico_sdk_init()

# The Pico-PIO-USB library (INTERFACE lib: pio_usb.c + generated .pio headers)
add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/deps/Pico-PIO-USB
                 ${CMAKE_CURRENT_BINARY_DIR}/pico_pio_usb)

# The test firmware itself
add_subdirectory(firmware)
