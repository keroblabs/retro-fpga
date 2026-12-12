#!/usr/bin/env bash
set -euo pipefail
test_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.." && pwd)
test_build=$(mktemp -d /tmp/apple_fpga_softswitch_tests.XXXXXX)
trap 'rm -rf -- "$test_build"' EXIT
cd -- "$test_root"
verilator_bin=${VERILATOR_BIN:-verilator}
"$verilator_bin" --lint-only --language 1364-2005 --Wall \
    --top-module softswitch verilog/softswitch/softswitch.v \
    > "$test_build/lint.log" 2>&1 || {
        cat "$test_build/lint.log"; exit 1;
    }
"$verilator_bin" --cc --exe --build --Wall --top-module softswitch \
    --Mdir "$test_build/model" -CFLAGS '-std=c++17' \
    verilog/softswitch/softswitch.v \
    "$test_root/verilog/softswitch/tests/softswitch_test.cpp" \
    > "$test_build/build.log" 2>&1 || {
        cat "$test_build/build.log"; exit 1;
    }
"$test_build/model/Vsoftswitch"
