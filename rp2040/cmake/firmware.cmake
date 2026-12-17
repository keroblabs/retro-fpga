# Shared production sources and ROM inputs for Pico and native verification.
include_guard(GLOBAL)
get_filename_component(RP2040_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)

set(RP2040_BOARD_ROM_HEADER "${RP2040_DIR}/../emulators/apple_iie/emulator/onboard/apple2rom.h")
set(RP2040_ROM_GENERATOR "${RP2040_DIR}/tools/prepare_rom.py")
set(RP2040_GENERATED "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(RP2040_ROM_MANIFEST "${RP2040_GENERATED}/rom-manifest.json")
set(RP2040_ROM_C "${RP2040_GENERATED}/boot-download-v1.c")
set(RP2040_ROM_ARTIFACTS "${RP2040_ROM_MANIFEST}" "${RP2040_ROM_C}"
    "${RP2040_GENERATED}/boot-download-v1.h" "${RP2040_GENERATED}/boot-download-v1.bin"
    "${RP2040_GENERATED}/apple-system.bin" "${RP2040_GENERATED}/rom-backing.bin")
set(RP2040_ROM_ARGS --apple-header "${RP2040_BOARD_ROM_HEADER}" --profile basic-no-slots
    --out-dir "${RP2040_GENERATED}")
add_custom_command(
    OUTPUT ${RP2040_ROM_ARTIFACTS}
    COMMAND "${Python3_EXECUTABLE}" "${RP2040_ROM_GENERATOR}" ${RP2040_ROM_ARGS}
    DEPENDS "${RP2040_ROM_GENERATOR}" "${RP2040_BOARD_ROM_HEADER}"
    COMMENT "Preparing pinned Apple ROM and no-slot BOOT_DOWNLOAD payload"
    VERBATIM)
# Check even when the outputs are up to date: an externally generated image
# with another profile (or a hand-edited artifact) must not enter the build.
add_custom_target(rp2040_rom
    COMMAND "${Python3_EXECUTABLE}" "${RP2040_ROM_GENERATOR}" ${RP2040_ROM_ARGS} --check
    DEPENDS ${RP2040_ROM_ARTIFACTS}
    VERBATIM)
add_library(rp2040_service STATIC
    "${RP2040_DIR}/source/app.c"
    "${RP2040_DIR}/source/iomem.c"
    "${RP2040_DIR}/source/keyboard.c"
    "${RP2040_DIR}/source/paddles.c"
    "${RP2040_DIR}/source/rom_download.c"
    "${RP2040_DIR}/source/spi_bitbang.c"
    "${RP2040_ROM_C}")
add_dependencies(rp2040_service rp2040_rom)
target_include_directories(rp2040_service PUBLIC "${RP2040_DIR}/source" "${RP2040_GENERATED}")
target_compile_features(rp2040_service PUBLIC c_std_11)
target_compile_options(rp2040_service PRIVATE -Wall -Wextra -Wpedantic)