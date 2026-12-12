#!/usr/bin/env bash
set -euo pipefail
ulimit -c 0
test_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.." && pwd)
test_build=$(mktemp -d /tmp/apple_fpga_cpu_bus_tests.XXXXXX)
trap 'rm -rf -- "$test_build"' EXIT
cd -- "$test_root"
verification="$test_root/verilog/verification"
includes=(-I"$verification/source" -I"$verification/framework" -I"$verification/system"
    -I"$verification/rtl_interface")
for source in framework/pipe.c system/t_threads_linux.c system/system_timer.c; do
    "${CC:-cc}" -DUNIX "${includes[@]}" -c "$verification/$source" \
        -o "$test_build/$(basename "${source%.c}").o"
done
sources=(verilog/apple_vga/apple_vga*.v verilog/apple_vga/video_addr_gen.v
    verilog/apple_vga/video_data.v verilog/p_memory/prom.v verilog/p_memory/pram.v
    verilog/cache/direct_mapped_cache.v verilog/sdram/mmu_addr_shuffle.v
    verilog/sdram/sdram_block.v verilog/sdram/sdram_mmu_bridge.v)
cxx_sources=("$verification"/rtl_interface/rtl_model*.cpp
    "$verification/tests/rtl_cpu_bus_test.cpp")
for hz in 100700000 50350000; do
    for cl in 2 3; do
        name="cpu_${hz}_cl${cl}"
        "${VERILATOR_BIN:-verilator}" --cc --exe --build -j 4 --pins-inout-enables \
            --top-module apple_vga_memory -GCLOCK_HZ="$hz" -GCAS_LATENCY="$cl" \
            --Mdir "$test_build/$name" \
            -CFLAGS "${includes[*]} -D_USE_SCREEN_WIDTH=1280 -D_USE_SCREEN_HEIGHT=960 -DTEST_CLOCK_HZ=$hz -DTEST_CL=$cl" \
            -LDFLAGS "$test_build/pipe.o $test_build/t_threads_linux.o $test_build/system_timer.o -pthread" \
            "${sources[@]}" "${cxx_sources[@]}" > "$test_build/$name.build.log" 2>&1 || {
                cat "$test_build/$name.build.log"; exit 1;
            }
        "$test_build/$name/Vapple_vga_memory"
    done
done
