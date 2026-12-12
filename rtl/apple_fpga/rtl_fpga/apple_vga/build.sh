#!/usr/bin/env bash
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
root=$(cd -- "$here/.." && pwd)
cd -- "$here"

if [[ -n ${VERILATOR_BIN:-} ]]; then
    verilator_bin=$VERILATOR_BIN
elif [[ -n ${VERILATOR_ROOT:-} && -x $VERILATOR_ROOT/bin/verilator ]]; then
    verilator_bin=$VERILATOR_ROOT/bin/verilator
elif [[ -x $HOME/Tools/verilator/bin/verilator ]]; then
    verilator_bin=$HOME/Tools/verilator/bin/verilator
else
    verilator_bin=verilator
fi
# Retain the historical optional top filename, without accepting another RTL tree.
if [[ $# -gt 1 || ( $# == 1 && $1 != apple_vga_memory.v && $1 != apple_vga_memory ) ]]; then
    echo "Usage: $0 [apple_vga_memory.v]" >&2
    exit 2
fi
sources=("$here"/apple_vga*.v "$here/video_addr_gen.v" "$here/video_data.v"
    "$root/p_memory/pram.v" "$root/p_memory/prom.v"
    "$root/cache/direct_mapped_cache.v" "$root/sdram/mmu_addr_shuffle.v"
    "$root/sdram/sdram_block.v" "$root/sdram/sdram_mmu_bridge.v")
# The model may be launched from any directory. Use the ROM in this checkout,
# not a developer's old home directory. Synthesis can override CHAR_ROM_FILE.
"$verilator_bin" --cc --build -Wall --pins-inout-enables \
    -D_DEBUG_GPIO -DEXTERNAL_CPU -DVERILATOR_RUN -DEXTERNAL_MEMORY \
    --top-module apple_vga_memory --Mdir "$here/obj_dir" \
    "-GCHAR_ROM_FILE=\"$here/charmap.hex\"" "${sources[@]}"
