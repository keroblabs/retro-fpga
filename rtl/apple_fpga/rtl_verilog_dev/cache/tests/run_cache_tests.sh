#!/usr/bin/env bash
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.." && pwd)
build_root=$(mktemp -d)
trap 'rm -rf -- "$build_root"' EXIT

run_case() {
    local name=$1 address_bits=$2 index_bits=$3 parallel=$4 clock_hz=$5
    local build_dir="$build_root/$name"
    mkdir -p -- "$build_dir"
    printf 'Testing %s\n' "$name"
    verilator --lint-only --language 1364-2005 --Wall \
        --top-module direct_mapped_cache -GADDR_WIDTH="$address_bits" \
        -GINDEX_BITS="$index_bits" -GPARALLEL_READS="$parallel" \
        "$root/verilog/p_memory/pram.v" "$root/verilog/cache/direct_mapped_cache.v" \
        >"$build_dir/lint.log" 2>&1 || { cat "$build_dir/lint.log"; return 1; }
    verilator --binary --timing --sv --assert -Wno-TIMESCALEMOD \
        -CFLAGS '-std=c++20' --Mdir "$build_dir" --top-module direct_mapped_cache_tb \
        -GADDR_WIDTH="$address_bits" -GINDEX_BITS="$index_bits" \
        -GPARALLEL_READS="$parallel" -GCLOCK_HZ="$clock_hz" \
        "$root/verilog/p_memory/pram.v" "$root/verilog/cache/direct_mapped_cache.v" \
        "$root/verilog/cache/tests/direct_mapped_cache_tb.sv" \
        >"$build_dir/build.log" 2>&1 || { cat "$build_dir/build.log"; return 1; }
    "$build_dir/Vdirect_mapped_cache_tb"
}

run_case default_sequential 24 8 0 100000000
run_case default_parallel 24 8 1 100000000
run_case small_sequential 24 1 0 50000000
run_case small_parallel 24 1 1 50000000
run_case narrow_tag_sequential 6 3 0 100000000
run_case narrow_tag_parallel 6 3 1 100000000
run_case larger_sequential 24 10 0 50000000
run_case larger_parallel 24 10 1 50000000
