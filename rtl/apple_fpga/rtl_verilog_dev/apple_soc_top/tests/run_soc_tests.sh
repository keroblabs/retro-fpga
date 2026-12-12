#!/usr/bin/env bash
set -euo pipefail
ulimit -c 0
soc_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.." && pwd)
soc_build=$(mktemp -d /tmp/apple_fpga_soc_tests.XXXXXX)
trap 'rm -rf -- "$soc_build"' EXIT
cd -- "$soc_root"
source verilog/apple_soc_top/sources.sh
for hz in 100700000 50350000; do
    "${VERILATOR_BIN:-verilator}" --lint-only --sv --Wall \
        --top-module apple_soc_top -GCLOCK_HZ="$hz" \
        "${soc_includes[@]}" "${soc_sources[@]}" \
        > "$soc_build/lint_$hz.log" 2>&1 || {
            cat "$soc_build/lint_$hz.log"; exit 1;
        }
    printf 'PASS SoC lint at %s Hz\n' "$hz"
    for cl in 2 3; do
        name="soc_${hz}_cl${cl}"
        "${VERILATOR_BIN:-verilator}" --binary --timing --sv --assert \
            -j 4 -CFLAGS '-std=c++20' -Wno-TIMESCALEMOD \
            --top-module apple_soc_top_tb -GCLOCK_HZ="$hz" -GCL="$cl" \
            --Mdir "$soc_build/$name" "${soc_includes[@]}" "${soc_sources[@]}" \
            verilog/sdram/tests/sdram_device_model.sv \
            verilog/apple_soc_top/tests/apple_soc_top_tb.sv \
            > "$soc_build/$name.build.log" 2>&1 || {
                cat "$soc_build/$name.build.log"; exit 1;
            }
        "$soc_build/$name/Vapple_soc_top_tb" > "$soc_build/$name.run.log" 2>&1 || {
            cat "$soc_build/$name.run.log"; exit 1;
        }
        rg '^PASS ' "$soc_build/$name.run.log"
    done
done
