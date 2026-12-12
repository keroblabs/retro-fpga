#!/usr/bin/env bash
set -euo pipefail
ulimit -c 0
verification=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
test_root=$(cd -- "$verification/../../rtl_fpga" && pwd)
test_build=$(mktemp -d /tmp/apple_fpga_cpu_bus_tests.XXXXXX)
trap 'rm -rf -- "$test_build"' EXIT
cd -- "$test_root"
includes=(-I"$verification/source" -I"$verification/framework" -I"$verification/system"
    -I"$verification/rtl_interface")
for source in framework/pipe.c system/t_threads_linux.c system/system_timer.c; do
    "${CC:-cc}" -DUNIX "${includes[@]}" -c "$verification/$source" \
        -o "$test_build/$(basename "${source%.c}").o"
done
sources=(apple_vga/apple_vga*.v apple_vga/video_addr_gen.v
    apple_vga/video_data.v p_memory/prom.v p_memory/pram.v
    cache/direct_mapped_cache.v sdram/mmu_addr_shuffle.v
    sdram/sdram_block.v sdram/sdram_mmu_bridge.v)
cxx_sources=("$verification"/rtl_interface/rtl_model*.cpp
    "$verification/tests/rtl_cpu_bus_test.cpp")
for hz in 100700000 50350000; do
    for cl in 2 3; do
        name="cpu_${hz}_cl${cl}"
        "${VERILATOR_BIN:-verilator}" --cc --exe --build -j 4 --pins-inout-enables \
            --top-module apple_vga_memory -GCLOCK_HZ="$hz" -GCAS_LATENCY="$cl" \
            "-GCHAR_ROM_FILE=\"$test_root/apple_vga/charmap.hex\"" \
            --Mdir "$test_build/$name" \
            -CFLAGS "${includes[*]} -D_USE_SCREEN_WIDTH=1280 -D_USE_SCREEN_HEIGHT=960 -DTEST_CLOCK_HZ=$hz -DTEST_CL=$cl" \
            -LDFLAGS "$test_build/pipe.o $test_build/t_threads_linux.o $test_build/system_timer.o -pthread" \
            "${sources[@]}" "${cxx_sources[@]}" > "$test_build/$name.build.log" 2>&1 || {
                cat "$test_build/$name.build.log"; exit 1;
            }
        "$test_build/$name/Vapple_vga_memory"
    done
done
