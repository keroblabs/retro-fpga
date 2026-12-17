#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
# VERILATOR_BIN is reserved by Verilator's Perl launcher, not a CLI path.
# Never propagate a stale value that could recursively launch the wrapper.
unset VERILATOR_BIN
verilator_cmd="${APPLE_VERILATOR:-verilator}"
ulimit -c 0
# Bound command duration; GNU timeout signals the process group.
for hz in 100700000 50350000; do
    echo "Lint apple_system at $hz Hz"
    timeout --kill-after=5s 120s "$verilator_cmd" --lint-only -Wall --top-module apple_system \
        -GCLOCK_HZ="$hz" \
        apple_system.v apple_system_mmu.v apple_system_memory_map.v \
        apple_system_io.v apple_system_mem_exp16.v apple_system_iomem.v \
        apple_system_spi.v apple_system_paddle.v apple_system_dma.v ../p_memory/{prom,pram}.v \
        ../sdcard/spi_sdcard_{block,command,engine,byte}.v
    echo "PASS apple_system lint $hz Hz"
done
