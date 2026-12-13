cmake_minimum_required(VERSION 3.16)
project(apple_system_verification LANGUAGES CXX)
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
    source/spi_controller.cpp source/phase3.cpp source/phase4.cpp)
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
    ${RTL_ROOT}/apple_system_paddle.v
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
        spi_reset_frames spi_mixed)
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
