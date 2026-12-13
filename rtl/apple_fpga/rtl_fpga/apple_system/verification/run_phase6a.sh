#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
unset VERILATOR_BIN
ulimit -c 0
filter=()
if [[ "${1:-}" == "--phase6a-only" && $# == 1 ]]; then
    filter=(-L phase6a)
elif [[ $# != 0 ]]; then
    echo "Usage: $0 [--phase6a-only]" >&2
    exit 2
fi
for hz in 100700000 50350000; do
    B="build-$hz"
    echo "Configure apple_system phase 6A at $hz Hz"
    cmake -S . -B "$B" -DCMAKE_BUILD_TYPE=Release -DSYSTEM_CLOCK_HZ="$hz"
    echo "Build with one job"
    cmake --build "$B" --parallel 1
    ctest --test-dir "$B" --output-on-failure -j1 "${filter[@]}"
done
