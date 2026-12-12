#!/usr/bin/env bash
set -euo pipefail
ulimit -c 0
test_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.." && pwd)
test_build=$(mktemp -d /tmp/apple_fpga_mmu_tests.XXXXXX)
trap 'rm -rf -- "$test_build"' EXIT
cd -- "$test_root"
verilator_bin=${VERILATOR_BIN:-verilator}
coverage_dir=${MMU_COVERAGE_DIR:-"$test_build/coverage"}
mkdir -p -- "$coverage_dir"
coverage_dir=$(cd -- "$coverage_dir" && pwd)
sources=(verilog/apple_mmu/mmu_addr.v verilog/apple_mmu/mmu_addr16.v
    verilog/apple_mmu/mmu_mem_map.v verilog/apple_mmu/mmu_mem_select.v
    verilog/apple_mmu/mmu_slot_ctrl.v)
"$verilator_bin" --lint-only --language 1364-2005 --Wall --top-module mmu_addr \
    "${sources[@]}" > "$test_build/lint.log" 2>&1 || {
        cat "$test_build/lint.log"; exit 1;
    }
"$verilator_bin" --cc --exe --build -j 4 --Wall --coverage-line --top-module mmu_addr \
    --Mdir "$test_build/mmu" -CFLAGS '-std=c++17' "${sources[@]}" \
    "$test_root/verilog/apple_mmu/tests/mmu_addr_test.cpp" \
    > "$test_build/mmu.build.log" 2>&1 || {
        cat "$test_build/mmu.build.log"; exit 1;
    }
"$test_build/mmu/Vmmu_addr" "$coverage_dir/mmu.dat"
"$verilator_bin" --lint-only --language 1364-2005 --Wall --top-module mmu_system_tb \
    "${sources[@]}" verilog/softswitch/softswitch.v verilog/apple_mmu/tests/mmu_system_tb.v \
    > "$test_build/system.lint.log" 2>&1 || {
        cat "$test_build/system.lint.log"; exit 1;
    }
"$verilator_bin" --cc --exe --build -j 4 --Wall --coverage-line --top-module mmu_system_tb \
    --Mdir "$test_build/system" -CFLAGS '-std=c++17' "${sources[@]}" \
    verilog/softswitch/softswitch.v verilog/apple_mmu/tests/mmu_system_tb.v \
    "$test_root/verilog/apple_mmu/tests/mmu_system_test.cpp" \
    > "$test_build/system.build.log" 2>&1 || {
        cat "$test_build/system.build.log"; exit 1;
    }
"$test_build/system/Vmmu_system_tb" "$coverage_dir/system.dat"
"${VERILATOR_COVERAGE_BIN:-verilator_coverage}" --write-info "$coverage_dir/coverage.info" \
    "$coverage_dir/mmu.dat" "$coverage_dir/system.dat"
python3 verilog/apple_mmu/tests/coverage_report.py "$coverage_dir/coverage.info" \
    "$coverage_dir/summary.json"
"$verilator_bin" --lint-only --language 1364-2005 --Wall --top-module softswitch \
    verilog/softswitch/softswitch.v > "$test_build/softswitch.lint.log" 2>&1 || {
        cat "$test_build/softswitch.lint.log"; exit 1;
    }
"$verilator_bin" --cc --exe --build -j 4 --Wall --top-module softswitch \
    --Mdir "$test_build/softswitch" -CFLAGS '-std=c++17' verilog/softswitch/softswitch.v \
    "$test_root/verilog/apple_mmu/tests/language_card_test.cpp" \
    > "$test_build/softswitch.build.log" 2>&1 || {
        cat "$test_build/softswitch.build.log"; exit 1;
    }
"$test_build/softswitch/Vsoftswitch"
for hz in 100700000 50350000; do
    "$verilator_bin" --binary --timing --sv --assert -j 4 -CFLAGS '-std=c++20' \
        -Wno-TIMESCALEMOD --top-module mmu_memory_tb -GCLOCK_HZ="$hz" \
        --Mdir "$test_build/memory_$hz" "${sources[@]}" \
        verilog/apple_vga/video_addr_gen.v verilog/cache/direct_mapped_cache.v \
        verilog/p_memory/pram.v verilog/sdram/mmu_addr_shuffle.v \
        verilog/sdram/sdram_block.v verilog/sdram/sdram_mmu_bridge.v \
        verilog/sdram/tests/sdram_device_model.sv verilog/apple_mmu/tests/mmu_memory_tb.sv \
        > "$test_build/memory_$hz.build.log" 2>&1 || {
            cat "$test_build/memory_$hz.build.log"; exit 1;
        }
    "$test_build/memory_$hz/Vmmu_memory_tb"
done
