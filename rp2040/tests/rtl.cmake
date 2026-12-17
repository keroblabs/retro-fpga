if(POLICY CMP0144)
    cmake_policy(SET CMP0144 NEW)
endif()
find_package(verilator REQUIRED HINTS "$ENV{VERILATOR_ROOT}" "$ENV{HOME}/Tools/verilator")
set(RP2040_RTL_CLOCKS "50350000;100700000" CACHE STRING "FPGA master clock profiles to simulate")
get_filename_component(RTL "${RP2040_DIR}/../rtl/apple_fpga/rtl_fpga" REALPATH)
set(CPU "${RTL}/../rtl_verilog_dev/65C816")
set(VERIFICATION "${RTL}/integration_verification")
set(VIDEO "${RTL}/verification/harness")
set(ADAPTER "${CMAKE_CURRENT_BINARY_DIR}/pin_adapter")
file(MAKE_DIRECTORY "${ADAPTER}")
foreach(file rtl_model_sdram.cpp rtl_model_sdram.h rtl_model_vga.cpp rtl_model_vga.h)
    configure_file("${VIDEO}/rtl_interface/${file}" "${ADAPTER}/${file}" COPYONLY)
endforeach()
configure_file("${VERIFICATION}/harness/rtl_model.h" "${ADAPTER}/rtl_model.h" COPYONLY)

set(FPGA_SOURCES
    "${RTL}/apple_fpga_cpu_top.v" "${RTL}/apple_fpga_cpu_adapter.v" "${RTL}/apple_fpga_core.v"
    "${RTL}/apple_system/apple_system.v" "${RTL}/apple_system/apple_system_mmu.v"
    "${RTL}/apple_system/apple_system_memory_map.v" "${RTL}/apple_system/apple_system_io.v"
    "${RTL}/apple_system/apple_system_mem_exp16.v" "${RTL}/apple_system/apple_system_iomem.v"
    "${RTL}/apple_system/apple_system_spi.v" "${RTL}/apple_system/apple_system_dma.v"
    "${RTL}/apple_system/apple_system_paddle.v"
    "${RTL}/sdcard/spi_sdcard_block.v" "${RTL}/sdcard/spi_sdcard_command.v"
    "${RTL}/sdcard/spi_sdcard_engine.v" "${RTL}/sdcard/spi_sdcard_byte.v"
    "${RTL}/apple_vga/apple_vga_memory.v" "${RTL}/apple_vga/apple_vga.v"
    "${RTL}/apple_vga/apple_vga_artifact.v" "${RTL}/apple_vga/apple_vga_clock_enables.v"
    "${RTL}/apple_vga/apple_vga_fetch.v" "${RTL}/apple_vga/apple_vga_line_buffer.v"
    "${RTL}/apple_vga/apple_vga_lores.v" "${RTL}/apple_vga/apple_vga_mmu_adapter.v"
    "${RTL}/apple_vga/apple_vga_palette.v" "${RTL}/apple_vga/apple_vga_timing.v"
    "${RTL}/apple_vga/apple_vga_unpack.v" "${RTL}/apple_vga/video_addr_gen.v"
    "${RTL}/apple_vga/video_data.v"
    "${RTL}/sdram/mmu_addr_shuffle.v" "${RTL}/sdram/sdram_block.v" "${RTL}/sdram/sdram_mmu_bridge.v"
    "${RTL}/cache/direct_mapped_cache.v" "${RTL}/p_memory/pram.v" "${RTL}/p_memory/prom.v"
    "${CPU}/P65C816.v" "${CPU}/mcode.v" "${CPU}/AddrGen.v" "${CPU}/ALU.v"
    "${CPU}/AddSubBCD.v" "${CPU}/BCDAdder.v" "${CPU}/adder4.v" "${CPU}/bit_adder.v")

foreach(hz IN LISTS RP2040_RTL_CLOCKS)
    if(NOT hz MATCHES "^(50350000|100700000)$")
        message(FATAL_ERROR "Unsupported FPGA clock ${hz}")
    endif()
    set(pins firmware_pins_${hz})
    add_executable(${pins} rtl_pins.cpp)
    target_compile_features(${pins} PRIVATE cxx_std_17)
    target_link_libraries(${pins} PRIVATE spi_wire_model)
    target_compile_definitions(${pins} PRIVATE INTEGRATION_CLOCK_HZ=${hz})
    verilate(${pins} TOP_MODULE apple_system_spi PREFIX Vapple_system_spi
        SOURCES "${RTL}/apple_system/apple_system_spi.v" VERILATOR_ARGS -Wall --assert)
    verilate(${pins} TOP_MODULE apple_system_paddle PREFIX Vapple_system_paddle
        SOURCES "${RTL}/apple_system/apple_system_paddle.v"
        VERILATOR_ARGS -Wall --assert -GCLOCK_HZ=${hz})
    add_test(NAME firmware.spi_wire.${hz} COMMAND ${pins})
    set_tests_properties(firmware.spi_wire.${hz} PROPERTIES LABELS "firmware_rtl" TIMEOUT 20)

    set(boot firmware_fpga_${hz})
    add_executable(${boot} rtl_boot.cpp "${ADAPTER}/rtl_model_sdram.cpp"
        "${ADAPTER}/rtl_model_vga.cpp" "${VIDEO}/system/system_timer.c")
    target_compile_features(${boot} PRIVATE cxx_std_17)
    target_link_libraries(${boot} PRIVATE spi_wire_model)
    target_include_directories(${boot} PRIVATE "${ADAPTER}" "${VIDEO}/source" "${VIDEO}/system"
        "${VERIFICATION}/source" "${RTL}/verification/source")
    target_compile_options(${boot} PRIVATE -UNDEBUG)
    target_compile_definitions(${boot} PRIVATE UNIX _USE_SCREEN_WIDTH=1280 _USE_SCREEN_HEIGHT=960
        INTEGRATION_HARDWARE_CPU_TOP INTEGRATION_CLOCK_HZ=${hz}
        INTEGRATION_REFI_NS=7812
        INTEGRATION_CHAR_ROM="${RTL}/apple_vga/charmap.hex"
        INTEGRATION_BOOT_ROM="${RTL}/apple_system/boot_rom.hex"
        INTEGRATION_ROM_BACKING="${RP2040_GENERATED}/rom-backing.bin")
    verilate(${boot} TOP_MODULE apple_fpga_cpu_top PREFIX Vapple_fpga_cpu_top
        SOURCES "${VERIFICATION}/hardware_cpu_lint.vlt" ${FPGA_SOURCES}
        OPT_FAST -O3 OPT_SLOW -O2
        VERILATOR_ARGS --pins-inout-enables -Wall --assert
            -D_DEBUG_GPIO -DVERILATOR_RUN -DEXTERNAL_MEMORY "-I${CPU}"
            "-GCHAR_ROM_FILE=\"${RTL}/apple_vga/charmap.hex\""
            "-GBOOT_ROM_FILE=\"${RTL}/apple_system/boot_rom.hex\""
            -GCLOCK_HZ=${hz} -GCAS_LATENCY=2 -GT_REFI_NS=7812)
    if(RP2040_ENABLE_SDCARD_ROM)
        add_test(NAME firmware.sd_rom_download.${hz} COMMAND ${boot} sd_rom_download)
        set(startup_test firmware.sd_rom_download.${hz})
    else()
        add_test(NAME firmware.basic_keyboard_paddles.${hz} COMMAND ${boot} basic_keyboard_paddles)
        set(startup_test firmware.basic_keyboard_paddles.${hz})
    endif()
    add_test(NAME firmware.boot_errors.${hz} COMMAND ${boot} boot_errors)
    set_tests_properties(${startup_test} firmware.boot_errors.${hz}
        PROPERTIES LABELS "firmware_rtl" TIMEOUT 1800)
endforeach()