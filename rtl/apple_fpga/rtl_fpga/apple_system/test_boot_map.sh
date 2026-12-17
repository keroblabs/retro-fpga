#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
# VERILATOR_BIN is reserved by Verilator's Perl launcher, not a CLI path.
# Never propagate a stale value that could recursively launch the wrapper.
unset VERILATOR_BIN
verilator_cmd="${APPLE_VERILATOR:-verilator}"
ulimit -c 0
# Bound command duration; GNU timeout signals the process group.
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
for hz in 100700000 50350000; do
    echo "Build boot_map_tb at $hz Hz (one build job)"
    timeout --kill-after=5s 180s "$verilator_cmd" --binary -j 1 --timing --sv --assert \
        -Wno-TIMESCALEMOD --top-module boot_map_tb -GCLOCK_HZ="$hz" \
        --Mdir "$work/$hz" tests/boot_map_tb.sv \
        apple_system.v apple_system_mmu.v apple_system_memory_map.v \
        apple_system_io.v apple_system_mem_exp16.v apple_system_iomem.v \
        apple_system_spi.v apple_system_paddle.v apple_system_dma.v ../p_memory/{prom,pram}.v \
        ../sdcard/spi_sdcard_{block,command,engine,byte}.v
    echo "Run boot_map_tb at $hz Hz"
    timeout --kill-after=5s 30s "$work/$hz/Vboot_map_tb"
done
