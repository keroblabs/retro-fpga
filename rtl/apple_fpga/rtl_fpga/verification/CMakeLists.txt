cmake_minimum_required(VERSION 3.16)
project(apple_video_verification LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Threads REQUIRED)
if(POLICY CMP0144)
    cmake_policy(SET CMP0144 NEW)
endif()
find_package(verilator REQUIRED HINTS "$ENV{VERILATOR_ROOT}" "$ENV{HOME}/Tools/verilator")

# Each build directory is one independently generated hardware profile.
set(VIDEO_CLOCK_HZ 100700000 CACHE STRING "Master clock (100700000 or 50350000)")
set(VIDEO_CAS_LATENCY 2 CACHE STRING "SDRAM CAS latency (2 or 3)")
set(VIDEO_REFI_NS 7812 CACHE STRING "Maximum SDRAM refresh interval in ns")
if(NOT VIDEO_CLOCK_HZ MATCHES "^(100700000|50350000)$")
    message(FATAL_ERROR "Unsupported VGA master clock")
endif()
if(NOT VIDEO_CAS_LATENCY MATCHES "^[23]$")
    message(FATAL_ERROR "Unsupported CAS latency")
endif()
if(NOT VIDEO_REFI_NS MATCHES "^(7812|3906|1953)$")
    message(FATAL_ERROR "Choose a supported refresh interval: 7812, 3906 or 1953 ns")
endif()
message(STATUS "Video profile: ${VIDEO_CLOCK_HZ} Hz, CAS ${VIDEO_CAS_LATENCY}, tREFI ${VIDEO_REFI_NS} ns")
set(RTL_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(HARNESS "${CMAKE_CURRENT_SOURCE_DIR}/harness")
set(CHAR_ROM "${RTL_ROOT}/apple_vga/charmap.hex")
get_filename_component(CHAR_ROM "${CHAR_ROM}" REALPATH)

add_executable(video_tests
    source/main.cpp
    source/video_reference.cpp
    ${HARNESS}/rtl_interface/rtl_model.cpp
    ${HARNESS}/rtl_interface/rtl_model_cpu.cpp
    ${HARNESS}/rtl_interface/rtl_model_sdram.cpp
    ${HARNESS}/rtl_interface/rtl_model_vga.cpp
    ${HARNESS}/framework/pipe.c
    ${HARNESS}/system/t_threads_linux.c
    ${HARNESS}/system/system_timer.c)
target_include_directories(video_tests PRIVATE
    ${HARNESS}/rtl_interface ${HARNESS}/framework
    ${HARNESS}/system ${HARNESS}/source)
target_compile_definitions(video_tests PRIVATE
    UNIX _USE_SCREEN_WIDTH=1280 _USE_SCREEN_HEIGHT=960
    VIDEO_CHAR_ROM="${CHAR_ROM}"
    VIDEO_CLOCK_HZ=${VIDEO_CLOCK_HZ} VIDEO_CAS_LATENCY=${VIDEO_CAS_LATENCY}
    VIDEO_REFI_NS=${VIDEO_REFI_NS})
# The inherited SDRAM pin model uses assert even in optimized builds.
target_compile_options(video_tests PRIVATE -UNDEBUG)
target_link_libraries(video_tests PRIVATE Threads::Threads)

set(RTL_SOURCES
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
# Build an isolated, fresh model; never link the SDL application's obj_dir.
# Override the ROM parameter so the executable is independent of cwd.
verilate(video_tests
    TOP_MODULE apple_vga_memory
    PREFIX Vapple_vga_memory
    SOURCES ${RTL_SOURCES}
    VERILATOR_ARGS --pins-inout-enables -Wall
        -D_DEBUG_GPIO -DEXTERNAL_CPU -DVERILATOR_RUN -DEXTERNAL_MEMORY
        "-GCHAR_ROM_FILE=\"${CHAR_ROM}\""
        -GCLOCK_HZ=${VIDEO_CLOCK_HZ} -GCAS_LATENCY=${VIDEO_CAS_LATENCY}
        -GT_REFI_NS=${VIDEO_REFI_NS})
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CHAR_ROM}")

enable_testing()
foreach(mode text40 text40_page2 text80 text80_alt_page2 aux_bank_isolation
        lores double_lores hires_mono hires_color dhires_mono dhires_color
        mixed40 mixed80)
    add_test(NAME video.${mode} COMMAND video_tests ${mode})
    set_tests_properties(video.${mode} PROPERTIES TIMEOUT 180
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

# Phase 2: preserve all original Phase 1 CTest names.
foreach(mode glyph40_alt glyph80 flash40 flash80_alt hires_vectors dhires_vectors)
    add_test(NAME video.${mode} COMMAND video_tests ${mode})
    set_tests_properties(video.${mode} PROPERTIES TIMEOUT 300 LABELS phase2
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

# Phase 3: dynamic operation in a single running production model.
foreach(mode live_pages live_hires_pages live_modes live_altchar scroll40 scroll80
        active_text_writes active_hires_writes midframe_page midline_modes)
    add_test(NAME video.${mode} COMMAND video_tests ${mode})
    set_tests_properties(video.${mode} PROPERTIES TIMEOUT 300 LABELS phase3
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

# Phase 4: CPU/cache/SDRAM stress with the live VGA output checked.
foreach(mode cache_coherence memory_random refresh_traffic reset_recovery)
    add_test(NAME video.${mode} COMMAND video_tests ${mode})
    set_tests_properties(video.${mode} PROPERTIES TIMEOUT 300 LABELS phase4
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()
