cmake_minimum_required(VERSION 3.16)
project(apple_system_verification LANGUAGES C CXX)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# VERILATOR_BIN belongs to Verilator itself, not our launcher selection.
unset(ENV{VERILATOR_BIN})
if(POLICY CMP0144)
    cmake_policy(SET CMP0144 NEW)
endif()
find_package(verilator REQUIRED HINTS "$ENV{VERILATOR_ROOT}" "$ENV{HOME}/Tools/verilator")
set(SYSTEM_CLOCK_HZ 100700000 CACHE STRING "Master clock (100700000 or 50350000)")
if(NOT SYSTEM_CLOCK_HZ MATCHES "^(100700000|50350000)$")
    message(FATAL_ERROR "Unsupported master clock")
endif()
get_filename_component(RTL_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." REALPATH)
set(BOOT_ROM "${RTL_ROOT}/boot_rom.hex")
add_executable(system_tests source/main.cpp source/cpu_bus.cpp
    source/memory_model.cpp source/mmu_reference.cpp
    source/iou_reference.cpp source/phase2.cpp
    source/spi_controller.cpp source/phase3.cpp source/phase4.cpp
    source/phase5.cpp source/phase6b.cpp)
target_compile_definitions(system_tests PRIVATE
    SYSTEM_CLOCK_HZ=${SYSTEM_CLOCK_HZ} SYSTEM_BOOT_ROM="${BOOT_ROM}")
set(RTL_SOURCES
    ${RTL_ROOT}/apple_system.v
    ${RTL_ROOT}/apple_system_mmu.v
    ${RTL_ROOT}/apple_system_memory_map.v
    ${RTL_ROOT}/apple_system_io.v
    ${RTL_ROOT}/apple_system_mem_exp16.v
    ${RTL_ROOT}/apple_system_iomem.v
    ${RTL_ROOT}/apple_system_spi.v
    ${RTL_ROOT}/apple_system_dma.v
    ${RTL_ROOT}/apple_system_paddle.v
    ${RTL_ROOT}/../sdcard/spi_sdcard_block.v
    ${RTL_ROOT}/../sdcard/spi_sdcard_command.v
    ${RTL_ROOT}/../sdcard/spi_sdcard_engine.v
    ${RTL_ROOT}/../sdcard/spi_sdcard_byte.v
    ${RTL_ROOT}/../p_memory/pram.v
    ${RTL_ROOT}/../p_memory/prom.v)
verilate(system_tests TOP_MODULE apple_system PREFIX Vapple_system
    SOURCES ${RTL_SOURCES}
    VERILATOR_ARGS -Wall --assert
        -GCLOCK_HZ=${SYSTEM_CLOCK_HZ}
        "-GBOOT_ROM_FILE=\"${BOOT_ROM}\"")
enable_testing()
foreach(case ram_0 ram_1 ram_2 ram_3 ram_4 ram_5 ram_6 ram_7
        address_space aux_banks language_card slot_rom boot_protection bus_timing)
    add_test(NAME system.${case} COMMAND system_tests ${case})
    set_tests_properties(system.${case} PROPERTIES LABELS phase1 TIMEOUT 300
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

# Phase 2 extends the accepted Phase 1 suite; all previous names are retained.
foreach(case iou_decode c00_matrix c05_matrix video_controls status_vblank
        io_alias_reset io_random)
    add_test(NAME system.${case} COMMAND system_tests ${case})
    set_tests_properties(system.${case} PROPERTIES LABELS phase2 TIMEOUT 300
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

# Phase 3: real SPI wire-level transport and CPU mailbox handshake.
foreach(case spi_tx_bytes spi_rx_bytes spi_duplex spi_framing spi_publish_edges
    spi_reset_frames spi_mixed sd_iomem mouse_irq)
    add_test(NAME system.${case} COMMAND system_tests ${case})
    set_tests_properties(system.${case} PROPERTIES LABELS phase3 TIMEOUT 300
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

# Phase 4: onboard peripheral values and cycle-accurate paddle timing.
foreach(case keyboard_values joystick_buttons peripheral_publish paddle_0 paddle_1
        paddle_2 paddle_3 paddle_triggers paddle_snapshot paddle_reset)
    add_test(NAME system.${case} COMMAND system_tests ${case})
    set_tests_properties(system.${case} PROPERTIES LABELS phase4 TIMEOUT 300
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

# Phase 5 reuses the existing software CPU, ROM backing/stream builders,
# and embedded XA. No legacy CPLD model or SDL is linked.
get_filename_component(REPO "${RTL_ROOT}/../../../.." REALPATH)
set(APPLE "${REPO}/emulators/apple_iie")
set(EMU "${APPLE}/emulator")
set(HOST "${REPO}/host_common")
set(XA "${APPLE}/xa_embedded")
find_package(Threads REQUIRED)
add_library(boot_support STATIC
    ${EMU}/rtl_cpu_65816/rtl_cpu_65816.c
    ${EMU}/disasm_65816/disasm_816.c
    ${EMU}/onboard/rom_backing.c
    ${EMU}/onboard/rom_download_stream.c
    ${HOST}/framework/timer.c
    ${HOST}/system/system_timer.c
    ${HOST}/system/t_threads.c
    ${HOST}/system/heap_mngr.c)
target_include_directories(boot_support PUBLIC
    ${EMU}/rtl_cpu_65816 ${EMU}/disasm_65816 ${EMU}/onboard
    ${APPLE}/cpld ${HOST}/system ${HOST}/framework)
target_link_libraries(boot_support PUBLIC Threads::Threads)
target_link_libraries(system_tests PRIVATE boot_support)

add_executable(boot_xa_host ${RTL_ROOT}/xa_host.c
    ${XA}/xa.c ${XA}/xaa.c ${XA}/xacharset.c ${XA}/xal.c
    ${XA}/xao.c ${XA}/xap.c ${XA}/xar.c ${XA}/xar2.c
    ${XA}/xat.c ${XA}/xau.c)
target_include_directories(boot_xa_host PRIVATE ${XA} ${HOST}/system)
set(SLOT7_ASM "${APPLE}/firmware/harddrive/slot7_hdd.asm")
set(SLOT7_BIN "${CMAKE_CURRENT_BINARY_DIR}/slot7_boot.bin")
add_custom_command(OUTPUT "${SLOT7_BIN}"
    COMMAND boot_xa_host "${SLOT7_ASM}" "${SLOT7_BIN}"
    DEPENDS boot_xa_host "${SLOT7_ASM}"
    WORKING_DIRECTORY "${APPLE}"
    VERBATIM)
add_custom_target(boot_slot7_image DEPENDS "${SLOT7_BIN}")
add_dependencies(system_tests boot_slot7_image)
target_compile_definitions(system_tests PRIVATE SYSTEM_SLOT7_BIN="${SLOT7_BIN}")

foreach(case boot_download boot_bad_envelope boot_bad_headers boot_bad_end
        boot_truncated boot_reset_retry)
    add_test(NAME system.${case} COMMAND system_tests ${case})
    set_tests_properties(system.${case} PROPERTIES LABELS phase5 TIMEOUT 300
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

# Phase 6A: isolated DMA engine; the accepted system_tests target is unchanged.
add_executable(dma_tests source/dma_tests.cpp)
target_compile_definitions(dma_tests PRIVATE SYSTEM_CLOCK_HZ=${SYSTEM_CLOCK_HZ})
verilate(dma_tests TOP_MODULE apple_system_dma PREFIX Vapple_system_dma
    SOURCES ${RTL_ROOT}/apple_system_dma.v VERILATOR_ARGS -Wall --assert)
foreach(case ownership transfers increment interlocks protection recovery
        strobes phase_alignment)
    add_test(NAME dma.${case} COMMAND dma_tests ${case})
    set_tests_properties(dma.${case} PROPERTIES LABELS phase6a TIMEOUT 60)
endforeach()

# Phase 6B: real SPI frames, both apple_system bus muxes.
foreach(case dma_spi_ownership dma_spi_mapped dma_spi_direct dma_spi_increment
        dma_spi_framing dma_spi_peripherals dma_spi_protection dma_spi_recovery)
    add_test(NAME system.${case} COMMAND system_tests ${case})
    set_tests_properties(system.${case} PROPERTIES LABELS phase6b TIMEOUT 300
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()
