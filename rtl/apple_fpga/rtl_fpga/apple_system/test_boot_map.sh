#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
for hz in 100700000 50350000; do
    "${VERILATOR_BIN:-verilator}" --binary --timing --sv --assert \
        -Wno-TIMESCALEMOD --top-module boot_map_tb -GCLOCK_HZ="$hz" \
        --Mdir "$work/$hz" tests/boot_map_tb.sv \
        apple_system.v apple_system_mmu.v apple_system_memory_map.v \
        apple_system_io.v apple_system_mem_exp16.v apple_system_iomem.v \
        apple_system_spi.v apple_system_paddle.v ../p_memory/prom.v
    "$work/$hz/Vboot_map_tb"
done
