# Standalone RP2040 firmware

This is the native Raspberry Pi Pico SDK firmware track of retro-fpga.
It must build without TimaOS v4.5, host_common, Verilator or Quartus.
TimaOS remains an independent development track; it is not a dependency
of the FPGA bring-up. This first executable is a GPIO25 LED heartbeat
on the QMTECH Cyclone V RP2040 daughterboard. No FPGA-facing GPIO, UART,
USB host/device, SPI, or storage is configured by the application.

## Toolchain on the devel Cup

Use CMake and Arm GNU GCC, not native x86 GCC. The initial SDK API
reference is tag 2.2.0; keep the SDK outside this repository. This is
a selected reproducible starting version, not a claim that it is latest.

```sh
sudo dnf install cmake make git python3 \
    arm-none-eabi-gcc-cs arm-none-eabi-gcc-cs-c++ \
    arm-none-eabi-binutils-cs arm-none-eabi-newlib

mkdir -p "$HOME/Tools"
git clone --branch 2.2.0 --depth 1 --recurse-submodules --shallow-submodules \
    https://github.com/raspberrypi/pico-sdk.git "$HOME/Tools/pico-sdk-2.2.0"
export PICO_SDK_PATH="$HOME/Tools/pico-sdk-2.2.0"
arm-none-eabi-gcc --version
git -C "$PICO_SDK_PATH" rev-parse HEAD
```

Reuse an existing SDK checkout if it is suitable; do not overwrite it.
Submodules will be useful for future TinyUSB work. No automatic SDK
download or picotool is needed for this first ELF-only application.

From the retro-fpga root:

```sh
cmake -S rp2040 -B rp2040/build -DCMAKE_BUILD_TYPE=Debug \
    -DPICO_SDK_PATH="$PICO_SDK_PATH"
cmake --build rp2040/build --parallel 4
arm-none-eabi-size rp2040/build/rp2040_bringup.elf
arm-none-eabi-readelf -h -lW rp2040/build/rp2040_bringup.elf
```

The SDK board header is `boards/qmtech_rp2040.h` and records the
actual detected 8 MiB flash. This target is linked using the SDK
`no_flash` configuration: the ELF is intended to run entirely in SRAM.
The root .gitignore already excludes build directories.

## First hardware test (Tray)

Do not program flash or use OpenOCD's `program` command. The factory
flash image is preserved. Transfer the ELF to the Tray using the normal
Tray-initiated SCP workflow, then inspect it with Arm readelf before
loading. For this RP2040 target, all file-backed LOAD segments must be
inside 0x20000000–0x20041fff, with their entire file-backed ranges inside
SRAM. The entry point must be inside SRAM (the Thumb bit may be set).
If any segment or entry falls outside this range, stop.

Use the already qualified FT232H SWD wiring at 1 MHz. With the ELF in
the current directory, and only if the above check passes, start OpenOCD:

```sh
openocd \
    -f interface/ftdi/ft232h-module-swd.cfg \
    -f target/rp2040.cfg \
    -c "adapter speed 1000" \
    -c "init; reset halt; targets rp2040.core0"
```

From a second terminal on the Tray, use a GDB build supporting Arm
(e.g. the Arm GNU toolchain's arm-none-eabi-gdb):

```sh
arm-none-eabi-gdb rp2040_bringup.elf
```

```gdb
target extended-remote localhost:3333
load
set $pc = _entry_point
continue
```

Expected: D1 changes state every 500 ms (one full cycle per second).
Do not drive any FPGA-connected lines during this test. A reset/power
cycle should return the RP2040 to its original flash firmware. Verify
the factory flash SHA-256 again before accepting preservation, as
successful RAM execution has not yet been demonstrated. This sequence
is proposed, not yet physically qualified.

## Development direction

1. Establish native GCC/SDK build and volatile LED/timer execution.
2. Agree safe UART pin ownership with the FPGA and add console output.
3. Agree SPI master pin mux, IRQ/ready and reset semantics; verify
   communication against isolated FPGA logic, then the existing IOMEM
   SPI mailbox ABI.
4. Implement ROM download and input services; add TinyUSB host only
   after protected external USB VBUS hardware is ready.
5. Add storage and other services after interfaces are verified.

Do not bind the FPGA-facing protocol to any particular OS. Keep it
compatible with existing IOMEM requirements, and keep future portable
protocol code separate from SDK-specific GPIO/SPI/USB implementation.
No TimaOS port, FPGA design change, flash write or pin allocation beyond
the dedicated LED is included in this first bring-up.

Hardware references:
- [RP2040 interface](../docs/hardware/qmtech-cyclone-v/rp2040-interface.md)
- [USB host power](../docs/hardware/qmtech-cyclone-v/usb-host-power.md)
- [Pico SDK documentation](https://www.raspberrypi.com/documentation/microcontrollers/c_sdk.html)

Initial source preparation only: SDK/GCC compilation, ELF inspection,
physical execution and flash preservation recheck remain pending.
