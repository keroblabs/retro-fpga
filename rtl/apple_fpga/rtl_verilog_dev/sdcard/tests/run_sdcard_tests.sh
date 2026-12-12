#!/usr/bin/env bash
set -euo pipefail
test_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.." && pwd)
test_build=$(mktemp -d /tmp/apple_fpga_sdcard_tests.XXXXXX)
trap 'rm -rf -- "$test_build"' EXIT
cd -- "$test_root"
verilator_bin=${VERILATOR_BIN:-verilator}
rtl=(verilog/p_memory/pram.v verilog/sdcard/spi_sdcard_command.v
     verilog/sdcard/spi_sdcard_byte.v verilog/sdcard/spi_sdcard_engine.v
     verilog/sdcard/spi_sdcard_block.v)

for hz in 100700000 50350000; do
    "$verilator_bin" --lint-only --language 1364-2005 --Wall \
        --top-module spi_sdcard_block -GCLOCK_HZ="$hz" "${rtl[@]}" \
        > "$test_build/lint_$hz.log" 2>&1 || {
            cat "$test_build/lint_$hz.log"; exit 1;
        }
done

run_case() {
    local name=$1 top=$2
    shift 2
    "$verilator_bin" --binary --timing --sv --assert -Wno-TIMESCALEMOD \
        -CFLAGS '-std=c++20' --top-module "$top" --Mdir "$test_build/$name" \
        "${rtl[@]}" "$@" > "$test_build/$name.build.log" 2>&1 || {
            cat "$test_build/$name.build.log"; exit 1;
        }
    "$test_build/$name/V$top" > "$test_build/$name.run.log" 2>&1 || {
        cat "$test_build/$name.run.log"; exit 1;
    }
    rg '^PASS ' "$test_build/$name.run.log"
}

run_case units spi_sdcard_units_tb verilog/sdcard/tests/spi_sdcard_units_tb.sv
run_case card_2p4 spi_sdcard_block_tb verilog/sdcard/tests/sd_spi_card_model.sv \
    verilog/sdcard/tests/spi_sdcard_block_tb.sv
run_case card_2p8 spi_sdcard_block_tb -GCLOCK_HZ=2800000 \
    verilog/sdcard/tests/sd_spi_card_model.sv verilog/sdcard/tests/spi_sdcard_block_tb.sv
