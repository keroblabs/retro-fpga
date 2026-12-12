#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
for hz in 100700000 50350000; do
    "${VERILATOR_BIN:-verilator}" --lint-only -Wall --top-module apple_system \
        -GCLOCK_HZ="$hz" \
        apple_system.v apple_system_mmu.v apple_system_memory_map.v \
        apple_system_io.v apple_system_mem_exp16.v apple_system_iomem.v \
        apple_system_spi.v apple_system_paddle.v apple_system_boot_stage0_rom.v
done
