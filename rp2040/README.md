# Standalone RP2040 firmware

This is the native Raspberry Pi Pico SDK firmware track of retro-fpga.
It must build without TimaOS v4.5, host_common, Verilator or Quartus.
TimaOS remains an independent development track; it is not a dependency
of the FPGA bring-up. This first executable is a GPIO25 LED heartbeat
on the QMTECH Cyclone V RP2040 daughterboard. No FPGA-facing GPIO, UART,
USB host/device, SPI, or storage is configured by the application.

For the complete build, transfer, SWD wiring, timer diagnostics and backup workflow, see [RP2040 workflow](../docs/rp2040-workflow.md).

## Toolchain on the devel Cup

Use CMake and Arm GNU GCC, not native x86 GCC. The initial SDK API
reference is tag 2.2.0; keep the SDK outside this repository. This is
a selected reproducible starting version, not a claim that it is latest.

```sh
sudo dnf install cmake make git python3 \
    arm-none-eabi-gcc-cs arm-none-eabi-gcc-cs-c++ \
    arm-none-eabi-binutils-cs arm-none-eabi-newlib

mkdir -p "$HOME/Tools"
git clone --branch 2.2.0 --depth 1 \
    https://github.com/raspberrypi/pico-sdk.git "$HOME/Tools/pico-sdk-2.2.0"
export PICO_SDK_PATH="$HOME/Tools/pico-sdk-2.2.0"
arm-none-eabi-gcc --version
git -C "$PICO_SDK_PATH" rev-parse HEAD
```

Reuse an existing SDK checkout and Arm GNU toolchain if suitable; do not overwrite them. The devel Cup successfully built with the existing ~/Tools/gcc_toolchain_arm toolchain and SDK 2.2.0 without any submodules. For that installation, export PICO_TOOLCHAIN_PATH="$HOME/Tools/gcc_toolchain_arm" and add its bin directory to PATH before configuring. Initialise TinyUSB separately when needed. No automatic SDK download or picotool is required.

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

Use the qualified FT232H SWD wiring at 1 MHz. The Tray can run the
standalone loader (copy the script and ELF to the Tray, or use a local
checkout of this branch):

```sh
bash program-rp2040.sh --sram rp2040_bringup.elf
```

The script checks the exact ELF copy for ARM Thumb entry and SRAM-only
LOAD ranges, then loads and verifies it with OpenOCD, selects core 0,
and resumes at the ELF startup address. The firmware sets the timer's
core 1 debug-pause policy after SDK startup.
No flash programming command is included.

### Debugger timer issue (physically confirmed)

The initial 500 ms application was built on devel with Pico SDK 2.2.0.
ELF entry 0x20000001; LOAD ranges 0x20000000–0x20004a6b
and 0x20041000–0x200417ff. SWD execution reached sleep_until()
at PC 0x20000c2c, but D1 stayed on. The RP2040 shared timer's
DBGPAUSE register (0x4005402c) can pause the timer when either
core is debug halted. After reset halt and resume of core 0,
core 1 may remain halted. Writing 0x00000002 to DBGPAUSE
clears the core 1 pause bit while preserving the core 0 pause bit.
The owner confirmed that the LED then blinked. This correction is volatile. The first automated loader attempted it
before entering the SDK runtime, but the owner reported that the LED
stopped blinking again. Pico SDK 2.2.0's runtime_init.c resets and
releases peripherals including TIMER before main(), restoring the
pause bits. Apply the correction at entry to main() instead using
hw_clear_bits(&timer_hw->dbgpause, TIMER_DBGPAUSE_DBG1_BITS).
This changes only the core 1 pause bit; the core 0 debug policy is
preserved. This is an RP2040 startup policy, not a portable protocol
requirement. Revisit when both cores are actively used. The loader no
longer attempts the premature register write.

Equivalent manual OpenOCD command, **only after SRAM ELF validation**:

```sh
openocd \
    -f /usr/share/openocd/scripts/interface/ftdi/ft232h-module-swd.cfg \
    -f /usr/share/openocd/scripts/target/rp2040.cfg \
    -c "adapter speed 1000" \
    -c "init; reset halt; targets rp2040.core0; load_image rp2040_bringup.elf 0 elf; verify_image rp2040_bringup.elf 0 elf; resume 0x20000000; shutdown"
```

The manual startup address above applies to the original verified ELF;
use the validated entry from the new ELF if it differs.

The updated application requests 200 ms on and 200 ms off
(400 ms period, 2.5 Hz). Rebuild, load and physically verify the faster
heartbeat. The original 500 ms heartbeat was qualified; the combined
loader's first attempt did not blink; the revised post-SDK startup
correction and 200 ms heartbeat were physically confirmed by the owner.
Factory flash preservation recheck remains pending. Do not drive
FPGA-connected lines during this test.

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

Initial SDK/GCC compilation, SRAM ELF inspection and physical 500 ms heartbeat passed per owner evidence. The initial 200 ms loader test did not blink; the revised post-SDK startup correction and faster heartbeat passed per owner confirmation. Flash preservation recheck remains pending.
