#!/usr/bin/env bash
set -euo pipefail
test_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.." && pwd)
test_build=$(mktemp -d /tmp/apple_fpga_sdram_tests.XXXXXX)
trap 'rm -rf -- "$test_build"' EXIT
cd -- "$test_root"
verilator_bin=${VERILATOR_BIN:-verilator}
tclsh verilog/sdram/tests/sdram_timing_test.tcl
run_core=1
if [[ ${1:-} == --mmu-only && $# == 1 ]]; then
    run_core=0
elif [[ $# != 0 ]]; then
    printf 'Usage: bash %s [--mmu-only]\n' "${BASH_SOURCE[0]}" >&2
    exit 2
fi

for hz in 100700000 50350000; do
    "$verilator_bin" --lint-only --language 1364-2005 --Wall \
        --top-module sdram_mmu_bridge -GCLOCK_HZ="$hz" \
        verilog/p_memory/pram.v verilog/cache/direct_mapped_cache.v \
        verilog/sdram/mmu_addr_shuffle.v verilog/sdram/sdram_block.v \
        verilog/sdram/sdram_mmu_bridge.v > "$test_build/lint_$hz.log" 2>&1 || {
            cat "$test_build/lint_$hz.log"; exit 1;
        }
done

run_case() {
    local name=$1 top=$2
    shift 2
    local sources=(verilog/sdram/sdram_block.v verilog/sdram/tests/sdram_device_model.sv "verilog/sdram/tests/$top.sv")
    if [[ $top == sdram_mmu_bridge_tb ]]; then
        sources+=(verilog/p_memory/pram.v verilog/cache/direct_mapped_cache.v
            verilog/sdram/mmu_addr_shuffle.v verilog/sdram/sdram_mmu_bridge.v)
    fi
    "$verilator_bin" --binary --timing --sv --assert -CFLAGS '-std=c++20' --top-module "$top" \
        -Wno-TIMESCALEMOD --Mdir "$test_build/$name" "$@" "${sources[@]}" \
        > "$test_build/$name.build.log" 2>&1 || {
            cat "$test_build/$name.build.log"; exit 1;
        }
    "$test_build/$name/V$top" > "$test_build/$name.run.log" 2>&1 || {
        cat "$test_build/$name.run.log"; exit 1;
    }
    # Show the assertion-backed outcome without generated compiler chatter.
    grep '^PASS ' "$test_build/$name.run.log"
}

if [[ $run_core == 1 ]]; then
run_case core_100p7_cl2 sdram_block_tb
run_case core_50p35_cl2 sdram_block_tb -GCLOCK_HZ=50350000
run_case core_100p7_cl3 sdram_block_tb -GCL=3
run_case core_50p35_cl3 sdram_block_tb -GCLOCK_HZ=50350000 -GCL=3
run_case core_100_cl2_grade75 sdram_block_tb -GCLOCK_HZ=100000000 -GSPEED_GRADE=75
run_case core_100p7_cl3_grade75 sdram_block_tb -GCL=3 -GSPEED_GRADE=75
run_case core_100p7_cl2_grade5 sdram_block_tb -GSPEED_GRADE=5
run_case core_50_queue1 sdram_block_tb -GCLOCK_HZ=50000000 -GQUEUE_DEPTH=1
run_case core_100_queue3 sdram_block_tb -GQUEUE_DEPTH=3
run_case core_50_fast_refresh sdram_block_tb -GCLOCK_HZ=50000000 -GREFI_NS=3906
run_case core_50_min_waits sdram_block_tb -GCLOCK_HZ=50000000 -GGUARD=0

# The slower -75 grade still cannot use CAS 2 at the 100.7 MHz clock.
"$verilator_bin" --binary --sv --assert -CFLAGS '-std=c++20' \
    --top-module sdram_block --Mdir "$test_build/reject_grade75_cl2" \
    -GSPEED_GRADE=75 verilog/sdram/sdram_block.v \
    > "$test_build/reject_grade75_cl2.build.log" 2>&1 || {
        cat "$test_build/reject_grade75_cl2.build.log"; exit 1;
    }
python3 - "$test_build/reject_grade75_cl2/Vsdram_block" <<'PY'
import resource
import subprocess
import sys
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
result = subprocess.run([sys.argv[1]], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
if result.returncode == 0 or 'invalid W9825G6KH timing/frequency/speed-grade' not in result.stdout:
    sys.exit('FAIL: RTL did not reject grade 75 CAS 2 at 100.7 MHz\n' + result.stdout)
print('PASS RTL rejects W9825G6KH grade 75 CAS 2 at 100.7 MHz')
PY
fi
run_case mmu_100p7_cl2 sdram_mmu_bridge_tb
run_case mmu_50p35_cl2 sdram_mmu_bridge_tb -GCLOCK_HZ=50350000
run_case mmu_100p7_cl3 sdram_mmu_bridge_tb -GCL=3
run_case mmu_50p35_cl3 sdram_mmu_bridge_tb -GCLOCK_HZ=50350000 -GCL=3
run_case mmu_50_fast_refresh sdram_mmu_bridge_tb -GCLOCK_HZ=50000000 -GREFI_NS=3906
run_case mmu_50_small_cache sdram_mmu_bridge_tb -GCLOCK_HZ=50000000 -GCACHE_INDEX_BITS=1

if [[ $run_core == 1 && -f rtl_interface/rtl_sdram.cpp && -d co-simulation/system ]]; then
"${CXX:-g++}" -std=c++17 -Wall -Wextra -Werror \
    -Iverilog/sdram/tests/support -Irtl_interface -Ico-simulation/system \
    rtl_interface/rtl_sdram.cpp verilog/sdram/tests/rtl_sdram_model_test.cpp \
    -o "$test_build/rtl_sdram_model_test"
"$test_build/rtl_sdram_model_test"
elif [[ $run_core == 1 ]]; then
    printf 'SKIP C++ SDRAM model test: rtl_interface/co-simulation sources are absent.\n'
fi
