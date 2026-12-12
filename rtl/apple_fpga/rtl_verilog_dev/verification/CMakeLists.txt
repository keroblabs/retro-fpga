cmake_minimum_required(VERSION 3.10)

set(MODULE_NAME         verification)
project(${MODULE_NAME} LANGUAGES C CXX)

add_definitions(-DUNIX)

set(RTL_MODEL           Vapple_vga_memory)
set(RTL_OBJ_DIR         ../apple_vga/obj_dir)
set(VERILATOR_INC       ~/Tools/verilator/include)

set(INCLUDE_DIRS        ./
                        ./rtl_interface
                        ./system
                        ./framework
                        ./sdl_library
                        ./source
                        ${RTL_OBJ_DIR}
                        ${VERILATOR_INC}
                        ${VERILATOR_INC}/vltstd
                    )

# Static libraries must precede the libraries that provide their dependencies.
set(RTL_LIBRARIES       ${RTL_MODEL}
                        verilated
                        pthread
                        SDL2
                        )

set(SOURCE_FILES        ./source/main.cpp

                        ./rtl_interface/rtl_model.cpp
                        ./rtl_interface/rtl_model_cpu.cpp
                        ./rtl_interface/rtl_model_sdram.cpp
                        ./rtl_interface/rtl_model_vga.cpp

                        ./framework/pipe.c
                        ./framework/timer.c
                        ./framework/heap_mngr.c

                        ./sdl_library/sdl_input.c
                        ./sdl_library/sdl_main.c
                        ./sdl_library/sdl_mouse.c
                        ./sdl_library/sdl_window.c

                        ./system/system_timer.c
                        ./system/t_threads_linux.c

                        )

add_definitions(-D_USE_SCREEN_WIDTH=1280)
add_definitions(-D_USE_SCREEN_HEIGHT=960)
add_definitions(-DMAC_OS_EMULATOR)
add_definitions(-D_USE_LINUX)

add_compile_options(-Wno-sign-compare)
add_definitions("-Wall")


include_directories(    ${INCLUDE_DIRS} )

link_directories(       ${RTL_OBJ_DIR})
add_executable(         ${MODULE_NAME}
                        ${SOURCE_FILES})


#add_dependencies(       ${MODULE_NAME}
##                        ${RTL_BLOCK_BUILD}
 #                       )

target_link_libraries(  ${MODULE_NAME}
                        ${RTL_LIBRARIES} )
