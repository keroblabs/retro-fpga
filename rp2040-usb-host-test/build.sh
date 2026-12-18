#!/usr/bin/env bash
#
# One-shot build for the RP2040 USB keyboard host test.
#
# Prerequisites: ARM GCC toolchain on PATH (arm-none-eabi-gcc), git, cmake,
#                make/ninja and python3 (used by pico-sdk tools).
#   Debian/Ubuntu: sudo apt install gcc-arm-none-eabi cmake ninja-build git python3
#
# Usage:
#   ./build.sh                   # build for Raspberry Pi Pico (RP2040)
#   PICO_BOARD=pico2 ./build.sh  # build for Pico 2 / RP2350 boards
#
# Tested combination (matches upstream CI): pico-sdk 1.5.1 / 2.0.0 / 2.1.0,
# tinyusb master, GCC 12.x.
set -euo pipefail
cd "$(dirname "$0")"

export PICO_BOARD="${PICO_BOARD:-pico}"
# pico-sdk tag to use. 2.3.1 verified with GCC 12/15 host toolchains;
# upstream CI also tests 1.5.1 / 2.0.0 / 2.1.0 (fine with GCC <= 14 hosts).
PICO_SDK_TAG="${PICO_SDK_TAG:-2.3.1}"

for tool in git cmake make python3; do
  command -v "$tool" >/dev/null || { echo "ERROR: $tool not found" >&2; exit 1; }
done
command -v arm-none-eabi-gcc >/dev/null || {
  echo "ERROR: arm-none-eabi-gcc not on PATH (install your ARM GCC toolchain)" >&2
  exit 1
}

mkdir -p deps
cd deps

# --- pico-sdk (tags have no 'v' prefix, e.g. 2.3.1 not v2.3.1) -------------
if [ ! -d pico-sdk ]; then
  echo "Cloning pico-sdk ${PICO_SDK_TAG}..."
  git clone --branch "$PICO_SDK_TAG" --depth 1 https://github.com/raspberrypi/pico-sdk.git
fi
echo "Updating tinyusb submodule..."
git -C pico-sdk submodule update --init --depth 1 lib/tinyusb
# The PIO USB host/device port lives in tinyusb master, not the pinned tag:
echo "Switching tinyusb to master..."
git -C pico-sdk/lib/tinyusb fetch --depth 1 origin master
git -C pico-sdk/lib/tinyusb checkout FETCH_HEAD

# --- Pico-PIO-USB library -----------------------------------------------------
if [ ! -d Pico-PIO-USB ]; then
  echo "Cloning Pico-PIO-USB..."
  git clone --depth 1 https://github.com/sekigon-gonnoc/Pico-PIO-USB.git
fi
cd ..

# --- configure + build ---------------------------------------------------------
echo "Configuring (PICO_BOARD=$PICO_BOARD)..."
if command -v ninja >/dev/null; then
  cmake -S . -B build -DPICO_BOARD="$PICO_BOARD" -G Ninja
else
  cmake -S . -B build -DPICO_BOARD="$PICO_BOARD"
fi

echo "Building..."
cmake --build build -j"$(nproc 2>/dev/null || echo 4)"

echo
echo "Done. Look in build/firmware/ for keyboard_host_test.uf2 / .hex / .bin"
ls -la build/firmware/keyboard_host_test.* 2>/dev/null || true
