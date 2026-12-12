#!/usr/bin/env bash
set -euo pipefail
test_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.." && pwd)
test_build=$(mktemp -d /tmp/apple_fpga_vga_tests.XXXXXX)
trap 'rm -rf -- "$test_build"' EXIT
cd -- "$test_root"
verilator_bin=${VERILATOR_BIN:-verilator}
selection=${1:---all}
if [[ $# -gt 1 || ( $selection != --all && $selection != --unit-only && $selection != --text-only && $selection != --mmu-only && $selection != --memory-only && $selection != --lint-only ) ]]; then
    printf 'Usage: bash %s [--all|--unit-only|--text-only|--mmu-only|--memory-only|--lint-only]\n' "${BASH_SOURCE[0]}" >&2
    exit 2
fi
sources=(verilog/apple_vga/apple_vga*.v verilog/apple_vga/video_addr_gen.v
    verilog/apple_vga/video_data.v verilog/p_memory/prom.v)
memory_sources=(verilog/p_memory/pram.v verilog/cache/direct_mapped_cache.v
    verilog/sdram/mmu_addr_shuffle.v verilog/sdram/sdram_block.v
    verilog/sdram/sdram_mmu_bridge.v)
for hz in 100700000 50350000; do
    "$verilator_bin" --lint-only --language 1364-2005 --Wall \
        --top-module apple_vga -GCLOCK_HZ="$hz" "${sources[@]}" \
        > "$test_build/lint_$hz.log" 2>&1 || {
            cat "$test_build/lint_$hz.log"; exit 1;
        }
    "$verilator_bin" --lint-only --language 1364-2005 --Wall \
        --top-module apple_vga_memory -GCLOCK_HZ="$hz" "${sources[@]}" "${memory_sources[@]}" \
        > "$test_build/lint_memory_$hz.log" 2>&1 || {
            cat "$test_build/lint_memory_$hz.log"; exit 1;
        }
done
"$verilator_bin" --lint-only --language 1364-2005 --Wall \
    --top-module apple_vga_mmu_adapter verilog/apple_vga/apple_vga_mmu_adapter.v \
    > "$test_build/lint_adapter.log" 2>&1 || {
        cat "$test_build/lint_adapter.log"; exit 1;
    }
"$verilator_bin" --lint-only --language 1364-2005 --Wall \
    --top-module video_data verilog/apple_vga/video_data.v verilog/p_memory/prom.v \
    > "$test_build/lint_text.log" 2>&1 || {
        cat "$test_build/lint_text.log"; exit 1;
    }
printf 'PASS VGA strict Verilog-2005 lint: VGA/memory at both master clocks, MMU adapter and text renderer\n'
if [[ $selection == --lint-only ]]; then
    exit 0
fi
run_case() {
    local top=$1 hz=$2
    local name="${top}_${hz}"
    local case_sources=("${sources[@]}" "verilog/apple_vga/tests/$top.sv")
    if [[ $top == apple_vga_mmu_tb || $top == apple_vga_memory_tb ]]; then
        case_sources+=("${memory_sources[@]}"
            verilog/sdram/tests/sdram_device_model.sv)
    fi
    "$verilator_bin" --binary --timing --sv --assert -CFLAGS '-std=c++20' \
        -Wno-TIMESCALEMOD --top-module "$top" -GCLOCK_HZ="$hz" \
        --Mdir "$test_build/$name" "${case_sources[@]}" \
        > "$test_build/$name.build.log" 2>&1 || {
            cat "$test_build/$name.build.log"; exit 1;
        }
    "$test_build/$name/V$top" > "$test_build/$name.run.log" 2>&1 || {
        cat "$test_build/$name.run.log"; exit 1;
    }
    grep '^PASS ' "$test_build/$name.run.log"
}
if [[ $selection == --all || $selection == --unit-only || $selection == --text-only ]]; then
    for hz in 100700000 50350000; do
        run_case video_data_tb "$hz"
    done
fi
if [[ $selection == --all || $selection == --unit-only ]]; then
    "${CXX:-g++}" -std=c++17 -Wall -Wextra -Werror \
        -Iverilog/apple_vga/tests/support -Iverilog/verification/rtl_interface \
        -Iverilog/verification/source \
        verilog/verification/rtl_interface/rtl_model_vga.cpp \
        verilog/apple_vga/tests/rtl_model_vga_test.cpp \
        -o "$test_build/rtl_model_vga_test"
    "$test_build/rtl_model_vga_test"
    for hz in 100700000 50350000; do
        run_case apple_vga_tb "$hz"
    done
fi
if [[ $selection == --all || $selection == --mmu-only ]]; then
    for hz in 100700000 50350000; do
        run_case apple_vga_mmu_tb "$hz"
    done
fi
if [[ $selection == --all || $selection == --memory-only ]]; then
    for hz in 100700000 50350000; do
        run_case apple_vga_memory_tb "$hz"
    done
fi
printf 'DEFERRED Phase 2: visual image-corner/margin review and exhaustive artifact-pattern acceptance.\n'
printf 'UNVERIFIED Phase 1: synthesis RAM inference and board-specific FPGA timing analysis.\n'
