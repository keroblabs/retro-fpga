#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
unset VERILATOR_BIN
ulimit -c 0
for hz in 100700000 50350000; do
    B="build-$hz"
    echo "Configure apple_system phase 1 at $hz Hz"
    cmake -S . -B "$B" -DCMAKE_BUILD_TYPE=Release -DSYSTEM_CLOCK_HZ="$hz"
    echo "Build with one job"
    cmake --build "$B" --parallel 1
    ctest --test-dir "$B" --output-on-failure -j1 -L phase1
done
