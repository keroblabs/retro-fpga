#!/usr/bin/env bash
set -euo pipefail
test_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.." && pwd)
test_build=$(mktemp -d /tmp/apple_fpga_uart_tests.XXXXXX)
trap 'rm -rf -- "$test_build"' EXIT
cd -- "$test_root"
verilator_bin=${VERILATOR_BIN:-verilator}
rtl=(verilog/uart_block/uart_block.v verilog/uart_block/uart_tx.v
     verilog/uart_block/uart_rx.v)

"$verilator_bin" --lint-only --language 1364-2005 --Wall -Wno-UNUSEDPARAM \
    -Iverilog/uart_block --top-module uart_block "${rtl[@]}" \
    > "$test_build/lint.log" 2>&1 || {
        cat "$test_build/lint.log"; exit 1;
    }
printf 'PASS Verilog-2005 lint\n'

"$verilator_bin" --binary --timing --sv --assert -Wno-TIMESCALEMOD \
    -CFLAGS '-std=c++20' -Iverilog/uart_block --top-module uart_block_tb \
    --Mdir "$test_build/model" "${rtl[@]}" \
    verilog/uart_block/tests/uart_block_tb.sv \
    > "$test_build/build.log" 2>&1 || {
        cat "$test_build/build.log"; exit 1;
    }
"$test_build/model/Vuart_block_tb" > "$test_build/run.log" 2>&1 || {
    cat "$test_build/run.log"; exit 1;
}
rg '^PASS ' "$test_build/run.log"
