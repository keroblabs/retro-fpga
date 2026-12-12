cmake_minimum_required(VERSION 3.10)
project(verification LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Threads REQUIRED)

# Only the promoted production RTL may provide the Verilated model.
get_filename_component(RTL_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../rtl_fpga" ABSOLUTE)
set(RTL_OBJ_DIR "${RTL_ROOT}/apple_vga/obj_dir")
set(RTL_MODEL Vapple_vga_memory)
set(VERILATOR_ROOT "$ENV{VERILATOR_ROOT}" CACHE PATH "Verilator installation root")
if(NOT VERILATOR_ROOT)
    if(EXISTS "$ENV{HOME}/Tools/verilator/include/verilated.h")
        set(VERILATOR_ROOT "$ENV{HOME}/Tools/verilator")
    else()
        if(DEFINED ENV{VERILATOR_BIN})
            set(VERILATOR_EXECUTABLE "$ENV{VERILATOR_BIN}")
        else()
            find_program(VERILATOR_EXECUTABLE verilator)
        endif()
        if(VERILATOR_EXECUTABLE)
            execute_process(COMMAND "${VERILATOR_EXECUTABLE}" --getenv VERILATOR_ROOT
                OUTPUT_VARIABLE VERILATOR_ROOT OUTPUT_STRIP_TRAILING_WHITESPACE
                RESULT_VARIABLE VERILATOR_ROOT_RESULT)
        endif()
    endif()
endif()
set(VERILATOR_INC "${VERILATOR_ROOT}/include")
if(NOT EXISTS "${VERILATOR_INC}/verilated.h")
    message(FATAL_ERROR "Set -DVERILATOR_ROOT=<installation> to the Verilator used by apple_vga/build.sh")
endif()
if(NOT EXISTS "${RTL_OBJ_DIR}/${RTL_MODEL}.h")
    message(FATAL_ERROR "Build the new RTL first: bash ${RTL_ROOT}/apple_vga/build.sh")
endif()
# Verilator archive names differ between releases. Resolve exact files in the
# production object directory; never fall back to an archived RTL library.
if(EXISTS "${RTL_OBJ_DIR}/lib${RTL_MODEL}.a")
    set(RTL_ARCHIVE "${RTL_OBJ_DIR}/lib${RTL_MODEL}.a")
elseif(EXISTS "${RTL_OBJ_DIR}/${RTL_MODEL}__ALL.a")
    set(RTL_ARCHIVE "${RTL_OBJ_DIR}/${RTL_MODEL}__ALL.a")
else()
    message(FATAL_ERROR "Missing generated model archive in ${RTL_OBJ_DIR}; run apple_vga/build.sh")
endif()

add_executable(verification
    source/main.cpp
    rtl_interface/rtl_model.cpp
    rtl_interface/rtl_model_cpu.cpp
    rtl_interface/rtl_model_sdram.cpp
    rtl_interface/rtl_model_vga.cpp
    framework/pipe.c
    framework/timer.c
    framework/heap_mngr.c
    sdl_library/sdl_input.c
    sdl_library/sdl_main.c
    sdl_library/sdl_mouse.c
    sdl_library/sdl_window.c
    system/system_timer.c
    system/t_threads_linux.c)
target_include_directories(verification PRIVATE
    . rtl_interface system framework sdl_library source
    "${RTL_OBJ_DIR}" "${VERILATOR_INC}" "${VERILATOR_INC}/vltstd")
target_compile_definitions(verification PRIVATE
    UNIX _USE_SCREEN_WIDTH=1280 _USE_SCREEN_HEIGHT=960 MAC_OS_EMULATOR _USE_LINUX)
target_compile_options(verification PRIVATE -Wall -Wno-sign-compare)
# Compile runtime support locally if this Verilator release did not archive it.
target_link_libraries(verification PRIVATE "${RTL_ARCHIVE}")
if(EXISTS "${RTL_OBJ_DIR}/libverilated.a")
    target_link_libraries(verification PRIVATE "${RTL_OBJ_DIR}/libverilated.a")
else()
    target_sources(verification PRIVATE "${VERILATOR_INC}/verilated.cpp")
    if(EXISTS "${VERILATOR_INC}/verilated_threads.cpp")
        target_sources(verification PRIVATE "${VERILATOR_INC}/verilated_threads.cpp")
    endif()
endif()
target_link_libraries(verification PRIVATE Threads::Threads SDL2 ${CMAKE_DL_LIBS})
