#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
unset VERILATOR_BIN
ulimit -c 0

# Default: run the established standalone baselines before the new wrapper.
# --integration-only is for iteration once the baselines are recorded.
case "${1:-}" in
    "") baseline=1 ;;
    --integration-only) baseline=0 ;;
    *) echo "Usage: $0 [--integration-only]" >&2; exit 2 ;;
esac
[[ $# -le 1 ]] || exit 2

if (( baseline )); then
    echo "Re-establish apple_system baseline (61 cases per clock)"
    bash ../apple_system/verification/run_phase6b.sh

    echo "Re-establish current apple_vga_memory baseline (33 cases)"
    V=../verification
    B="$V/build-6c-baseline"
    cmake -S "$V" -B "$B" -DCMAKE_BUILD_TYPE=Release \
        -DVIDEO_CLOCK_HZ=100700000 -DVIDEO_CAS_LATENCY=2 -DVIDEO_REFI_NS=7812
    cmake --build "$B" --parallel 1
    ctest --test-dir "$B" --output-on-failure -j1
fi

for hz in 100700000 50350000; do
    B="build-$hz-cl2-refi7812"
    echo "Configure apple_fpga_core integration at $hz Hz, CAS 2"
    cmake -S . -B "$B" -DCMAKE_BUILD_TYPE=Release \
        -DINTEGRATION_CLOCK_HZ="$hz" -DINTEGRATION_CAS_LATENCY=2 \
        -DINTEGRATION_REFI_NS=7812
    cmake --build "$B" --parallel 1
    ctest --test-dir "$B" --output-on-failure -j1
done
