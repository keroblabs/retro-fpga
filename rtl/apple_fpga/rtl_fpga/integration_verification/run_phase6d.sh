#!/usr/bin/env bash
# Hardware CPU qualification plus all applicable accepted FPGA regressions.
set -euo pipefail
cd "$(dirname "$0")"
unset VERILATOR_BIN
ulimit -c 0

case "${1:-}" in
    "") full=1 ;;
    --hardware-only) full=0 ;;
    *) echo "Usage: $0 [--hardware-only]" >&2; exit 2 ;;
esac
[[ $# -le 1 ]] || exit 2

# Keep opt-in hardware builds separate from the existing Phase 6C
# build directories and cache settings. Test all supported profiles.
for hz in 100700000 50350000; do
    for cas in 2 3; do
        for refi in 7812 3906 1953; do
            profile="$hz-cl$cas-refi$refi"
            B="build-hardware-$profile"
            echo "=== Phase 6D hardware CPU: $profile ==="
            cmake -S . -B "$B" -DCMAKE_BUILD_TYPE=Release \
                -DINTEGRATION_HARDWARE_CPU=ON \
                -DINTEGRATION_CLOCK_HZ="$hz" \
                -DINTEGRATION_CAS_LATENCY="$cas" \
                -DINTEGRATION_REFI_NS="$refi"
            cmake --build "$B" --target hardware_cpu_tests --parallel 1
            # Only this target was built; the external CPU target in
            # this build is deliberately not executed.
            ctest --test-dir "$B" -L '^phase6d$' \
                --output-on-failure -j1 --stop-on-failure
        done
    done
done

if (( full )); then
    echo "=== Standalone FPGA bootstrap map (including invalid cycles) ==="
    bash ../apple_system/test_boot_map.sh
    echo "=== Standalone SDRAM and timing qualification ==="
    bash ../sdram/tests/run_sdram_tests.sh
    echo "=== Accepted Phase 6C default regression ==="
    bash ./run_phase6c.sh
    echo "=== Accepted Phase 6C extended timing matrix ==="
    bash ./run_phase6c_matrix.sh
fi

echo "PASS Phase 6D hardware matrix and requested regressions"
