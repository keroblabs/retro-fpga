cmake_minimum_required(VERSION 3.16)
project(apple_fpga_integration_verification LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
unset(ENV{VERILATOR_BIN})
if(POLICY CMP0144)
    cmake_policy(SET CMP0144 NEW)
endif()
find_package(verilator REQUIRED HINTS "$ENV{VERILATOR_ROOT}" "$ENV{HOME}/Tools/verilator")

set(INTEGRATION_CLOCK_HZ 100700000 CACHE STRING "Master clock")
set(INTEGRATION_CAS_LATENCY 2 CACHE STRING "SDRAM CAS latency")
set(INTEGRATION_REFI_NS 7812 CACHE STRING "SDRAM refresh interval in ns")
if(NOT INTEGRATION_CLOCK_HZ MATCHES "^(100700000|50350000)$")
    message(FATAL_ERROR "Unsupported master clock")
endif()
if(NOT INTEGRATION_CAS_LATENCY MATCHES "^[23]$")
    message(FATAL_ERROR "Unsupported CAS latency")
endif()
if(NOT INTEGRATION_REFI_NS MATCHES "^(7812|3906|1953)$")
    message(FATAL_ERROR "Unsupported refresh interval")
endif()

get_filename_component(RTL_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." REALPATH)
set(VIDEO_HARNESS "${RTL_ROOT}/verification/harness")
set(VIDEO_REFERENCE "${RTL_ROOT}/verification/source")
set(SYSTEM_REFERENCE "${RTL_ROOT}/apple_system/verification/source")
set(BOOT_ROM "${RTL_ROOT}/apple_system/boot_rom.hex")
set(CHAR_ROM "${RTL_ROOT}/apple_vga/charmap.hex")

# Compile exact existing pin model/capture sources against a local model
# type adapter. Quoted includes require the copied sources and adapter to
# share a directory. configure_file tracks the canonical sources as inputs;
# no duplicate maintained pin-model code and no changes to the old suite.
set(ADAPTER "${CMAKE_CURRENT_BINARY_DIR}/pin_adapter")
file(MAKE_DIRECTORY "${ADAPTER}")
foreach(file rtl_model_sdram.cpp rtl_model_sdram.h rtl_model_vga.cpp rtl_model_vga.h)
    configure_file("${VIDEO_HARNESS}/rtl_interface/${file}"
                   "${ADAPTER}/${file}" COPYONLY)
endforeach()
configure_file(harness/rtl_model.h "${ADAPTER}/rtl_model.h" COPYONLY)
# Compile the accepted SPI wire scheduler unchanged. Its Driver adapter
# advances the integrated master clock, never synthesizes a bus response.
foreach(file spi_controller.cpp spi_controller.h)
    configure_file("${SYSTEM_REFERENCE}/${file}" "${ADAPTER}/${file}" COPYONLY)
endforeach()
configure_file(harness/cpu_bus.h "${ADAPTER}/cpu_bus.h" COPYONLY)

add_executable(integration_tests
    source/main.cpp
    source/boot_api_headers.cpp
    "${VIDEO_REFERENCE}/video_reference.cpp"
    "${ADAPTER}/spi_controller.cpp"
    "${SYSTEM_REFERENCE}/mmu_reference.cpp"
    "${SYSTEM_REFERENCE}/iou_reference.cpp"
    "${ADAPTER}/rtl_model_sdram.cpp"
    "${ADAPTER}/rtl_model_vga.cpp")
target_include_directories(integration_tests PRIVATE
    "${ADAPTER}" "${VIDEO_HARNESS}/source" "${VIDEO_HARNESS}/system"
    "${SYSTEM_REFERENCE}" "${VIDEO_REFERENCE}")
target_compile_definitions(integration_tests PRIVATE
    UNIX _USE_SCREEN_WIDTH=1280 _USE_SCREEN_HEIGHT=960
    INTEGRATION_CLOCK_HZ=${INTEGRATION_CLOCK_HZ}
    INTEGRATION_CAS_LATENCY=${INTEGRATION_CAS_LATENCY}
    INTEGRATION_REFI_NS=${INTEGRATION_REFI_NS}
    INTEGRATION_BOOT_ROM="${BOOT_ROM}"
    INTEGRATION_CHAR_ROM="${CHAR_ROM}")
target_compile_options(integration_tests PRIVATE -UNDEBUG)

set(RTL_SOURCES
    ${RTL_ROOT}/apple_fpga_core.v
    ${RTL_ROOT}/apple_system/apple_system.v
    ${RTL_ROOT}/apple_system/apple_system_mmu.v
    ${RTL_ROOT}/apple_system/apple_system_memory_map.v
    ${RTL_ROOT}/apple_system/apple_system_io.v
    ${RTL_ROOT}/apple_system/apple_system_mem_exp16.v
    ${RTL_ROOT}/apple_system/apple_system_iomem.v
    ${RTL_ROOT}/apple_system/apple_system_spi.v
    ${RTL_ROOT}/apple_system/apple_system_dma.v
    ${RTL_ROOT}/apple_system/apple_system_paddle.v
    ${RTL_ROOT}/sdcard/spi_sdcard_block.v
    ${RTL_ROOT}/sdcard/spi_sdcard_command.v
    ${RTL_ROOT}/sdcard/spi_sdcard_engine.v
    ${RTL_ROOT}/sdcard/spi_sdcard_byte.v
    ${RTL_ROOT}/apple_vga/apple_vga_memory.v
    ${RTL_ROOT}/apple_vga/apple_vga.v
    ${RTL_ROOT}/apple_vga/apple_vga_artifact.v
    ${RTL_ROOT}/apple_vga/apple_vga_clock_enables.v
    ${RTL_ROOT}/apple_vga/apple_vga_fetch.v
    ${RTL_ROOT}/apple_vga/apple_vga_line_buffer.v
    ${RTL_ROOT}/apple_vga/apple_vga_lores.v
    ${RTL_ROOT}/apple_vga/apple_vga_mmu_adapter.v
    ${RTL_ROOT}/apple_vga/apple_vga_palette.v
    ${RTL_ROOT}/apple_vga/apple_vga_timing.v
    ${RTL_ROOT}/apple_vga/apple_vga_unpack.v
    ${RTL_ROOT}/apple_vga/video_addr_gen.v
    ${RTL_ROOT}/apple_vga/video_data.v
    ${RTL_ROOT}/sdram/mmu_addr_shuffle.v
    ${RTL_ROOT}/sdram/sdram_block.v
    ${RTL_ROOT}/sdram/sdram_mmu_bridge.v
    ${RTL_ROOT}/cache/direct_mapped_cache.v
    ${RTL_ROOT}/p_memory/pram.v
    ${RTL_ROOT}/p_memory/prom.v)
verilate(integration_tests
    TOP_MODULE apple_fpga_core PREFIX Vapple_fpga_core
    SOURCES ${RTL_SOURCES}
    VERILATOR_ARGS --pins-inout-enables -Wall --assert
        -D_DEBUG_GPIO -DEXTERNAL_CPU -DVERILATOR_RUN -DEXTERNAL_MEMORY
        "-GCHAR_ROM_FILE=\"${CHAR_ROM}\""
        "-GBOOT_ROM_FILE=\"${BOOT_ROM}\""
        -GCLOCK_HZ=${INTEGRATION_CLOCK_HZ}
        -GCAS_LATENCY=${INTEGRATION_CAS_LATENCY}
        -GT_REFI_NS=${INTEGRATION_REFI_NS})

enable_testing()
add_test(NAME integration.wiring_reset COMMAND integration_tests wiring_reset)
set_tests_properties(integration.wiring_reset PROPERTIES LABELS phase6c0
    TIMEOUT 180 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

# Phase 6C-1: real CPU cycles, actual physical SDRAM responses.
foreach(case startup_prom local_io memory_bus)
    add_test(NAME integration.${case} COMMAND integration_tests ${case})
    set_tests_properties(integration.${case} PROPERTIES LABELS phase6c1
        TIMEOUT 180 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

# Phase 6C-2: actual SPI-driven DMA and integrated all-bank coherence.
foreach(case cpu_banks dma_mapped dma_direct dma_coherence dma_peripherals)
    add_test(NAME integration.${case} COMMAND integration_tests ${case})
    set_tests_properties(integration.${case} PROPERTIES LABELS phase6c2
        TIMEOUT 180 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

# Phase 6C-3: pixel-level verification through actual Apple interfaces.
foreach(case video_text video_graphics video_live video_dma video_aux_isolation)
    add_test(NAME integration.${case} COMMAND integration_tests ${case})
    set_tests_properties(integration.${case} PROPERTIES LABELS phase6c3
        TIMEOUT 300 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

# Phase 6C-4: sustained mixed traffic and reset recovery.
foreach(case stress_mixed reset_cpu reset_dma)
    add_test(NAME integration.${case} COMMAND integration_tests ${case})
    set_tests_properties(integration.${case} PROPERTIES LABELS phase6c4
        TIMEOUT 600 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

# Phase 6C-5: same production CPU, ROM producer and XA build as Phase 5.
get_filename_component(REPO "${RTL_ROOT}/../../.." REALPATH)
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
target_link_libraries(integration_tests PRIVATE boot_support)

add_executable(boot_xa_host ${RTL_ROOT}/apple_system/xa_host.c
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
add_dependencies(integration_tests boot_slot7_image)
target_compile_definitions(integration_tests PRIVATE INTEGRATION_SLOT7_BIN="${SLOT7_BIN}")


foreach(case boot_download boot_truncated boot_reset_retry)
    add_test(NAME integration.${case} COMMAND integration_tests ${case})
    set_tests_properties(integration.${case} PROPERTIES LABELS phase6c5
        TIMEOUT 3600 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

# Phase 6D is opt-in until hardware CPU qualification. The accepted
# external-CPU target and test counts are otherwise unchanged.
option(INTEGRATION_HARDWARE_CPU "Build autonomous P65C816 integration tests" OFF)
if(INTEGRATION_HARDWARE_CPU)
    set(CPU_RTL "${RTL_ROOT}/../rtl_verilog_dev/65C816")
    # Use the existing core, no second maintained CPU implementation.
    set(CPU_SOURCES
        "${CPU_RTL}/P65C816.v" "${CPU_RTL}/mcode.v"
        "${CPU_RTL}/AddrGen.v" "${CPU_RTL}/ALU.v"
        "${CPU_RTL}/AddSubBCD.v" "${CPU_RTL}/BCDAdder.v"
        "${CPU_RTL}/adder4.v" "${CPU_RTL}/bit_adder.v")
    foreach(cpu_source IN LISTS CPU_SOURCES)
        if(NOT EXISTS "${cpu_source}")
            message(FATAL_ERROR "Existing CPU source missing: ${cpu_source}")
        endif()
    endforeach()
    # Fast pin-level CPU-only interrupt/status regression. No boot ROM,
    # FPGA fabric, SDRAM or VGA model is needed for this target.
    add_executable(cpu_status_tests source/cpu_status.cpp)
    verilate(cpu_status_tests
        TOP_MODULE P65C816 PREFIX VP65C816
        SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/hardware_cpu_lint.vlt" ${CPU_SOURCES}
        VERILATOR_ARGS -Wall --assert "-I${CPU_RTL}")
    add_test(NAME hardware_cpu.cpu_status COMMAND cpu_status_tests)
    set_tests_properties(hardware_cpu.cpu_status PROPERTIES LABELS phase6d
        TIMEOUT 60 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

    add_executable(hardware_cpu_tests
        source/hardware_cpu.cpp
        "${ADAPTER}/spi_controller.cpp"
        "${SYSTEM_REFERENCE}/mmu_reference.cpp"
        "${SYSTEM_REFERENCE}/iou_reference.cpp"
        "${ADAPTER}/rtl_model_sdram.cpp"
        "${ADAPTER}/rtl_model_vga.cpp")
    target_include_directories(hardware_cpu_tests PRIVATE
        "${ADAPTER}" "${VIDEO_HARNESS}/source" "${VIDEO_HARNESS}/system"
        "${SYSTEM_REFERENCE}" "${VIDEO_REFERENCE}" "${RTL_ROOT}/sdcard/tests")
    set(SD_DIR "${RTL_ROOT}/sdcard")
    set(SD_SLOT_BIN "${CMAKE_CURRENT_BINARY_DIR}/sdcard-slot7.bin")
    set(SD_PROBE_BIN "${CMAKE_CURRENT_BINARY_DIR}/sd-boot-probe.bin")
    set(IRQ_PROBE_ASM "${CMAKE_CURRENT_SOURCE_DIR}/tests/irq_lc_probe.asm")
    set(IRQ_PROBE_BIN "${CMAKE_CURRENT_BINARY_DIR}/irq-lc-probe.bin")
    add_custom_command(OUTPUT "${IRQ_PROBE_BIN}"
        COMMAND boot_xa_host "${IRQ_PROBE_ASM}" "${IRQ_PROBE_BIN}"
        DEPENDS boot_xa_host "${IRQ_PROBE_ASM}" VERBATIM)
    add_custom_target(irq_probe_image DEPENDS "${IRQ_PROBE_BIN}")
    add_custom_command(OUTPUT "${SD_SLOT_BIN}" "${SD_PROBE_BIN}"
        COMMAND boot_xa_host "${SD_DIR}/hdd_src_sdcard.asm" "${SD_SLOT_BIN}"
        COMMAND boot_xa_host "${SD_DIR}/tests/sd_boot_probe.asm" "${SD_PROBE_BIN}"
        DEPENDS boot_xa_host "${SD_DIR}/hdd_src_sdcard.asm" "${SD_DIR}/tests/sd_boot_probe.asm"
        VERBATIM)
    add_custom_target(sd_boot_images DEPENDS "${SD_SLOT_BIN}" "${SD_PROBE_BIN}")
    target_compile_definitions(hardware_cpu_tests PRIVATE
        UNIX _USE_SCREEN_WIDTH=1280 _USE_SCREEN_HEIGHT=960
        INTEGRATION_HARDWARE_CPU_TOP
        INTEGRATION_CLOCK_HZ=${INTEGRATION_CLOCK_HZ}
        INTEGRATION_CAS_LATENCY=${INTEGRATION_CAS_LATENCY}
        INTEGRATION_REFI_NS=${INTEGRATION_REFI_NS}
        INTEGRATION_BOOT_ROM="${BOOT_ROM}"
        INTEGRATION_CHAR_ROM="${CHAR_ROM}"
        INTEGRATION_SLOT7_BIN="${SLOT7_BIN}"
        INTEGRATION_SD_SLOT_BIN="${SD_SLOT_BIN}"
        INTEGRATION_SD_PROBE_BIN="${SD_PROBE_BIN}"
        INTEGRATION_IRQ_PROBE_BIN="${IRQ_PROBE_BIN}"
        INTEGRATION_PRODOS_DISK="${APPLE}/images/harddrive/hdd_01.bin")
    target_compile_options(hardware_cpu_tests PRIVATE -UNDEBUG)
    # Only the ROM producer objects are referenced from this archive;
    # the hardware test never calls or drives the software CPU.
    target_link_libraries(hardware_cpu_tests PRIVATE boot_support)
    add_dependencies(hardware_cpu_tests boot_slot7_image sd_boot_images irq_probe_image)
    verilate(hardware_cpu_tests
        TOP_MODULE apple_fpga_cpu_top PREFIX Vapple_fpga_cpu_top
        SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/hardware_cpu_lint.vlt"
            "${RTL_ROOT}/apple_fpga_cpu_top.v"
            "${RTL_ROOT}/apple_fpga_cpu_adapter.v"
            ${RTL_SOURCES} ${CPU_SOURCES}
        VERILATOR_ARGS --pins-inout-enables -Wall --assert
            -D_DEBUG_GPIO -DVERILATOR_RUN -DEXTERNAL_MEMORY
            "-I${CPU_RTL}"
            "-GCHAR_ROM_FILE=\"${CHAR_ROM}\""
            "-GBOOT_ROM_FILE=\"${BOOT_ROM}\""
            -GCLOCK_HZ=${INTEGRATION_CLOCK_HZ}
            -GCAS_LATENCY=${INTEGRATION_CAS_LATENCY}
            -GT_REFI_NS=${INTEGRATION_REFI_NS})
    foreach(case cpu_reset cpu_dma cpu_boot cpu_irq_lc)
        add_test(NAME hardware_cpu.${case} COMMAND hardware_cpu_tests ${case})
        set_tests_properties(hardware_cpu.${case} PROPERTIES LABELS phase6d
            TIMEOUT 3600 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    endforeach()
    foreach(case sd_boot_sdhc sd_boot_sdsc sd_prodos_image)
        add_test(NAME hardware_cpu.${case} COMMAND hardware_cpu_tests ${case})
        set_tests_properties(hardware_cpu.${case} PROPERTIES LABELS sdcard
            TIMEOUT 3600 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    endforeach()
endif()
