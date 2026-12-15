#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
unset VERILATOR_BIN
ulimit -c 0

case "${1:-}" in
    "") stress_only=0 ;;
    --stress-only) stress_only=1 ;;
    *) echo "Usage: $0 [--stress-only]" >&2; exit 2 ;;
esac
[[ $# -le 1 ]] || exit 2

for hz in 100700000 50350000; do
    for cas in 2 3; do
        for refi in 7812 1953; do
            profile="$hz-cl$cas-refi$refi"
            echo "=== Phase 6C matrix: $profile ==="
            if (( ! stress_only )); then
                V=../verification
                VB="$V/build-6c-$profile"
                cmake -S "$V" -B "$VB" -DCMAKE_BUILD_TYPE=Release \
                    -DVIDEO_CLOCK_HZ="$hz" -DVIDEO_CAS_LATENCY="$cas" \
                    -DVIDEO_REFI_NS="$refi"
                cmake --build "$VB" --parallel 1
                ctest --test-dir "$VB" --output-on-failure -j1
            fi
            B="build-$profile"
            cmake -S . -B "$B" -DCMAKE_BUILD_TYPE=Release \
                -DINTEGRATION_CLOCK_HZ="$hz" -DINTEGRATION_CAS_LATENCY="$cas" \
                -DINTEGRATION_REFI_NS="$refi"
            cmake --build "$B" --parallel 1
            if (( stress_only )); then
                ctest --test-dir "$B" -L phase6c4 --output-on-failure -j1
            else
                ctest --test-dir "$B" --output-on-failure -j1
            fi
        done
    done
done
