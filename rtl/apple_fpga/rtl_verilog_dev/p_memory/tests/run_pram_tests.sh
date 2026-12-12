#!/usr/bin/env bash
set -euo pipefail
memory_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
test_build=$(mktemp -d /tmp/apple_fpga_pram_tests.XXXXXX)
trap 'rm -rf -- "$test_build"' EXIT
verilator_bin=${VERILATOR_BIN:-verilator}

lint_case() {
    local name=$1
    shift
    "$verilator_bin" --lint-only --language 1364-2005 --Wall --top-module pram \
        "$@" "$memory_root/pram.v" > "$test_build/$name.lint.log" 2>&1 || {
            cat "$test_build/$name.lint.log"
            exit 1
        }
}

lint_case default
lint_case cache -GDATA_WIDTH=46 -GDEPTH=64
lint_case video -GDATA_WIDTH=32 -GDEPTH=37
lint_case single_bits -GDATA_WIDTH=1 -GDEPTH=13
lint_case single_word -GDATA_WIDTH=24 -GDEPTH=1
lint_case pixels -GDATA_WIDTH=56 -GDEPTH=16
lint_case explicit_address -GDATA_WIDTH=16 -GDEPTH=5 -GADDR_WIDTH=3

"$verilator_bin" --binary --timing --sv --top-module pram_tb \
    -CFLAGS "-std=c++20" -Wno-TIMESCALEMOD --Mdir "$test_build/obj" \
    "$memory_root/pram.v" "$memory_root/tests/pram_tb.sv" \
    > "$test_build/build.log" 2>&1 || {
        cat "$test_build/build.log"
        exit 1
    }
"$test_build/obj/Vpram_tb"
