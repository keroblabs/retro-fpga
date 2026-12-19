cmake_minimum_required(VERSION 3.18)
project(rp2040_firmware_verification LANGUAGES C)
include(CTest)
include(../cmake/firmware.cmake)

option(RP2040_TEST_SANITIZERS "Build a second native unit test with ASan and UBSan" ON)
option(RP2040_TEST_RTL "Test the portable firmware against the unchanged FPGA and hardware CPU" OFF)
set(RP2040_TEST_KEYBOARD_PIO_HEADER "" CACHE FILEPATH "Generated keyboard_rx.pio.h from the enabled Pico build")
if(RP2040_TEST_KEYBOARD_PIO_HEADER)
    add_test(NAME firmware.keyboard_pio_waveform COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/check_keyboard_rx.py" "${RP2040_TEST_KEYBOARD_PIO_HEADER}")
endif()
set(RP2040_TEST_SPI_PIO_HEADER "" CACHE FILEPATH "Generated fpga_spi.pio.h from the Pico build")
if(RP2040_TEST_SPI_PIO_HEADER)
    add_test(NAME firmware.spi_pio_waveform COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/check_fpga_spi.py" "${RP2040_TEST_SPI_PIO_HEADER}")
endif()

set(ONBOARD "${RP2040_DIR}/../emulators/apple_iie/emulator/onboard")
add_executable(rom_parity rom_parity.c "${ONBOARD}/rom_backing.c" "${ONBOARD}/rom_download_stream.c")
target_include_directories(rom_parity PRIVATE "${ONBOARD}" "${RP2040_DIR}/../host_common/system")
target_link_libraries(rom_parity PRIVATE rp2040_service)
target_compile_options(rom_parity PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME firmware.rom_parity COMMAND rom_parity
    "${RP2040_GENERATED}/rom-backing.bin" "${RP2040_GENERATED}/boot-download-v1.bin"
    ${RP2040_SLOT_ROM_INPUTS})
add_test(NAME firmware.rom_generator COMMAND "${Python3_EXECUTABLE}" -B -m unittest discover
    -s "${CMAKE_CURRENT_SOURCE_DIR}" -p test_prepare_rom.py)
add_test(NAME firmware.keyboard_swd_probe COMMAND "${Python3_EXECUTABLE}" -B -m unittest discover
    -s "${CMAKE_CURRENT_SOURCE_DIR}" -p test_keyboard_probe.py)

add_library(spi_wire_model STATIC spi_bitbang.c)
target_link_libraries(spi_wire_model PUBLIC rp2040_service)
target_compile_options(spi_wire_model PRIVATE -Wall -Wextra -Wpedantic)
add_executable(firmware_unit test_firmware.c)
target_link_libraries(firmware_unit PRIVATE spi_wire_model)
target_compile_options(firmware_unit PRIVATE -Wall -Wextra -Wpedantic)
foreach(case wire mailbox boot faults keyboard hid akd)
    add_test(NAME firmware.native_${case} COMMAND firmware_unit ${case})
endforeach()

if(RP2040_TEST_SANITIZERS AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" AND UNIX)
    include(CheckCSourceCompiles)
    set(CMAKE_REQUIRED_FLAGS "-fsanitize=address,undefined")
    check_c_source_compiles("int main(void) { return 0; }" RP2040_HAS_TEST_SANITIZERS)
    unset(CMAKE_REQUIRED_FLAGS)
    if(RP2040_HAS_TEST_SANITIZERS)
        # Keep the shared production library uninstrumented for long RTL runs.
        get_target_property(sources rp2040_service SOURCES)
        add_executable(firmware_sanitized test_firmware.c spi_bitbang.c ${sources})
        add_dependencies(firmware_sanitized rp2040_rom)
        target_include_directories(firmware_sanitized PRIVATE "${RP2040_DIR}/source" "${RP2040_GENERATED}")
        target_compile_features(firmware_sanitized PRIVATE c_std_11)
        target_compile_options(firmware_sanitized PRIVATE -Wall -Wextra -Wpedantic
            -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(firmware_sanitized PRIVATE -fsanitize=address,undefined)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            # Avoid PIE/ASLR collisions with the sanitizer shadow mapping.
            target_compile_options(firmware_sanitized PRIVATE -fno-pie)
            target_link_options(firmware_sanitized PRIVATE -no-pie)
        endif()
        add_test(NAME firmware.native_sanitized COMMAND firmware_sanitized all)
        set_tests_properties(firmware.native_sanitized PROPERTIES
            ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1")
    endif()
endif()

if(RP2040_TEST_RTL)
    enable_language(CXX)
    include(rtl.cmake)
endif()
add_executable(ethernet_phy_unit test_ethernet_phy.c)
target_include_directories(ethernet_phy_unit PRIVATE "${RP2040_DIR}/source/ethernet")
target_compile_options(ethernet_phy_unit PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME firmware.ethernet_phy COMMAND ethernet_phy_unit)
