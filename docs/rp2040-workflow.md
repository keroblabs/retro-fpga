# RP2040 development workflow — native Pico SDK

**Scope:** QMTECH Cyclone V daughterboard, RP2040, native C firmware.  
**Baseline:** Pico SDK 2.2.0, existing Arm GNU toolchain, OpenOCD 0.12.0, FT232H SWD.  
**Qualification:** owner confirmed both the original 500 ms heartbeat and the revised 200 ms heartbeat with automated SRAM loading on 2026-12-11/12. Flash preservation recheck and persistent programming/recovery are not yet qualified.

## 1. Machines and responsibilities

| Machine | Responsibility |
| --- | --- |
| devel (development Cup) | Git source, CMake, Arm GCC, SDK, ELF inspection |
| devel-rtl (synthesis Cup) | Not involved in RP2040 compilation |
| Tray (physical Fedora host, hostname host) | Physical USB/SWD, SCP retrieval, OpenOCD, observation and backups |

The Tray initiates SSH/SCP to Cups. No USB passthrough, IOMMU changes or Cup-to-Tray SSH. Use the same FT232H adapter as the [Cyclone V workflow](cyclone-v-workflow.md), but with the SWD harness instead of the JTAG harness. Do not connect both harnesses simultaneously. Power off before changing wiring.

The standalone firmware under `rp2040/` does not depend on TimaOS v4.5, host_common, Verilator, Quartus or the Apple emulator. TimaOS development proceeds in parallel. Preserve an OS-independent FPGA transport contract.

## 2. One-time setup on devel

Use the existing toolchain at `~/Tools/gcc_toolchain_arm`. Install CMake, Make, Git and Python 3 if missing. Only install distribution Arm GCC/Newlib packages if no suitable existing toolchain is available; do not mix compiler and library installations.

~~~sh
export PICO_TOOLCHAIN_PATH="$HOME/Tools/gcc_toolchain_arm"
export PATH="$PICO_TOOLCHAIN_PATH/bin:$PATH"
arm-none-eabi-gcc --version
arm-none-eabi-g++ --version
cmake --version
~~~

For a fresh SDK checkout (skip clone if the directory already exists):

~~~sh
mkdir -p "$HOME/Tools"
git clone --branch 2.2.0 --depth 1 \
    https://github.com/raspberrypi/pico-sdk.git \
    "$HOME/Tools/pico-sdk-2.2.0"
export PICO_SDK_PATH="$HOME/Tools/pico-sdk-2.2.0"
git -C "$PICO_SDK_PATH" fsck --full
git -C "$PICO_SDK_PATH" describe --tags --exact-match
git -C "$PICO_SDK_PATH" rev-parse HEAD
git -C "$PICO_SDK_PATH" submodule status
~~~

Expected tag 2.2.0, commit `a1438dff1d38bd9c65dbd693f0e5db4b9ae91779`. Detached HEAD and absent remote branches are normal for this shallow tag checkout. A leading minus in submodule status means uninitialised. GPIO, timers, UART, SPI, DMA and PIO do not require the optional submodules. The LED build succeeded without any. When USB host work starts, initialise just TinyUSB:

~~~sh
git -C "$PICO_SDK_PATH" submodule update --init --depth 1 lib/tinyusb
~~~

Do not recursively clone every optional network/Bluetooth submodule for initial bring-up. The original recursive clone reported ENOSPC despite ample guest and host storage; the cause was not established. The main SDK passed fsck. For a recurrence, inspect df -h, df -i, findmnt, quotas/host backing storage and kernel logs before repair or deletion.

## 3. Repository and build

Repository: `keroblabs/retro-fpga`. At initial bring-up the branch was `multi-fpga-rp2040-work`; owner integration branch is `multi-fpga-reorg`. Use the branch assigned to the current task. Check for local changes before switching or pulling. From the repository root on devel:

~~~sh
pwd
git status -sb
git branch --show-current
git pull --ff-only
git log -1 --oneline
~~~

Stop if pull fails; do not build or copy stale output. Record the source revision and any uncommitted changes. The printed absolute repository path is needed for Tray SCP.

| Path | Purpose |
| --- | --- |
| rp2040/CMakeLists.txt | Standalone GNU C11/CXX/ASM build |
| rp2040/boards/qmtech_rp2040.h | Board definition; GPIO25 LED, actual 8 MiB flash |
| rp2040/source/main.c, rp2040/source/board_rp2040.c | Cooperative firmware startup and board-specific GPIO/timer/UART policy |
| rp2040/build/ | Ignored CMake output |
| scripts/program-rp2040.sh | Tray-only SRAM ELF loader |

The CMake project imports the external SDK before project(), selects qmtech_rp2040, links pico_stdlib, disables UART/USB stdio, disables picotool and selects pico_set_binary_type(... no_flash). No UF2 or flash-linked target is required.

The commands below are for the Apple IIe on Tray with the [Hobbytronics keyboard wired to GPIO18](rp2040-firmware/04-keyboard-paddles.md). **Enable `RP2040_ENABLE_KEYBOARD_UART=ON` for that board.** The CMake default is off because GPIO18 is shared with daughterboard J1 TDO. A keyboard-disabled build still completes the [FPGA ROM bootstrap](rp2040-firmware/readme.md) at 2 MHz and reaches Applesoft, but cannot receive keys. Keep headless builds in a separate build directory. The host build needs Python 3.8+ to verify and generate the pinned no-slot payload.

First configure (repeat environment exports in new shell):

~~~sh
export PICO_SDK_PATH="$HOME/Tools/pico-sdk-2.2.0"
export PICO_TOOLCHAIN_PATH="$HOME/Tools/gcc_toolchain_arm"
export PATH="$PICO_TOOLCHAIN_PATH/bin:$PATH"

cmake -S rp2040 -B rp2040/build/auto-reset-2mhz \
    -DCMAKE_BUILD_TYPE=Debug \
    -DPICO_SDK_PATH="$PICO_SDK_PATH" \
    -DPICO_TOOLCHAIN_PATH="$PICO_TOOLCHAIN_PATH" \
    -DRP2040_ENABLE_KEYBOARD_UART=ON \
    -DRP2040_KEYBOARD_BAUD=9600 \
    -DRP2040_SPI_HZ=2000000 &&
cmake --build rp2040/build/auto-reset-2mhz --parallel 4
~~~

Normal edit/build loop after initial configure:

~~~sh
cmake --build rp2040/build/auto-reset-2mhz --parallel 4
~~~

If switching SDK, toolchain or board settings, configure into a fresh build directory rather than using a stale CMake cache. Keep generated files out of Git.

## 4. Inspect and identify the artifact

On devel:

~~~sh
arm-none-eabi-size rp2040/build/auto-reset-2mhz/rp2040_bringup.elf
arm-none-eabi-readelf -h -lW rp2040/build/auto-reset-2mhz/rp2040_bringup.elf
sha256sum rp2040/build/auto-reset-2mhz/rp2040_bringup.elf scripts/program-rp2040.sh
~~~

ELF32 little-endian ARM executable, Thumb entry (bit 0 set), executable entry in a file-backed LOAD segment, all LOAD virtual and physical ranges including memory reservations within 0x20000000–0x20041fff (264 KiB SRAM). No flash LOAD range at 0x10000000. Stop if any range is outside SRAM. The loader independently validates these conditions.

Original 500 ms build evidence (not a fixed size requirement for future builds):

| Field | Value |
| --- | --- |
| Entry | 0x20000001 |
| LOAD 0 | 0x20000000, file size 0x3ea0, memory size 0x4a6c |
| LOAD 1 | 0x20041000, file size 0, memory size 0x800 |
| size output | text 19992, data 128, bss 972 bytes |

## 5. One-time Tray setup and SWD wiring

OpenOCD 0.12.0 and Python 3 are required on Tray; Arm GCC or GDB is not required by the loader. Install Fedora openocd/python3 packages if missing. Verify the installed configuration files:

~~~sh
openocd --version
lsusb -d 0403:6014
ls -l /usr/share/openocd/scripts/interface/ftdi/ft232h-module-swd.cfg \
      /usr/share/openocd/scripts/target/rp2040.cfg
~~~

Use the verified DAOKAI FT232H, 3.3 V logic, independent target power and common ground. JP4 on the RP2040 daughterboard is SWD; identify signal labels/orientation before connection.

| FT232H | RP2040 SWD |
| --- | --- |
| AD0 | SWCLK |
| AD1 | SWDIO through 470 ohm series resistor |
| AD2 | SWDIO directly (same target node as AD1 resistor output) |
| AD3 | Unused |
| GND | GND |

Do not feed adapter power into the board. Disconnect JTAG harness when using SWD. The mini USB J4 does not supply VBUS; see [USB host power](hardware/qmtech-cyclone-v/usb-host-power.md). No USB host/device setup is required for the heartbeat.

Detection only, without reset or programming:

~~~sh
openocd \
    -f /usr/share/openocd/scripts/interface/ftdi/ft232h-module-swd.cfg \
    -f /usr/share/openocd/scripts/target/rp2040.cfg \
    -c "adapter speed 1000" \
    -c "init; targets; shutdown"
~~~

Expected both Cortex-M0+ r0p1 cores; DPIDR 0x0bc12477, DLPIDR 0x00000001 and 0x10000001. Four breakpoints and two watchpoints per core. GDB ports 3333 and 3334. Transport-already-selected warning occurred in successful tests.

### Selecting the SWD programmer

When separate FT232H adapters are connected for FPGA JTAG and RP2040 SWD,
the standalone script automatically probes each adapter using OpenOCD until
both RP2040 SWD debug-port identities are detected and both cores examined.
Use `bash program-rp2040.sh --detect` for a probe without resetting or loading
the firmware. An optional `RP2040_FTDI_PORT` override limits detection to that
port; see [the Cyclone V workflow](cyclone-v-workflow.md#selecting-the-correct-ft232h-when-both-programmers-are-attached).
For manual OpenOCD commands,
also insert `-c "adapter usb location $RP2040_FTDI_PORT"` before `init` when both
adapters are connected. This does not change the SRAM-only programming policy.

## 6. Download to Tray and execute (normal cycle)

On Tray, copy the GPIO18-enabled ELF from the build in section 3. Set `DEVEL_REPO` to the actual absolute repository path on devel. The distinct local name and fresh directory prevent accidentally loading a headless or legacy ELF.

~~~sh
DEVEL_REPO=/home/marcio/Projects/emulators/retro-fpga
mkdir -p "$HOME/Tools/fpga" &&
    run=$(mktemp -d "$HOME/Tools/fpga/keyboard-run.XXXXXX") &&
    cd "$run" &&
    scp "marcio@devel:$DEVEL_REPO/rp2040/build/auto-reset-2mhz/rp2040_bringup.elf" rp2040-gpio18.elf &&
    scp "marcio@devel:$DEVEL_REPO/scripts/program-rp2040.sh" . &&
    sha256sum rp2040-gpio18.elf program-rp2040.sh
~~~

Stop if either copy fails or its SHA-256 does not match the corresponding result on devel. With the matching Cyclone V bitstream already loaded, leave KEY1 released. Run the standalone loader from the same directory; no bundle or probe is needed:

~~~sh
bash program-rp2040.sh --sram rp2040-gpio18.elf
~~~

The script copies the input to a temporary directory, validates the ELF program headers with Python, extracts the Thumb startup address with bit 0 cleared, checks LOAD ranges including memory size, prints the checksum, resets and halts the target, selects core 0, loads and verifies the ELF, resumes at its startup entry and exits OpenOCD. No flash programming path exists. Check the OpenOCD output and physically observe D1.

The firmware asserts and releases FPGA reset via GPIO3 after resume. At the Applesoft `]` prompt, try `PRINT 2+3`. If the keyboard is silent, check the ELF hash and confirm the build enabled GPIO18 RX before changing wiring. If the correct ELF still fails, see the [keyboard diagnostics](rp2040-firmware/04-keyboard-paddles.md#diagnose-a-running-board-without-reloading-it).

LED-only baseline: GPIO25 changed state every 200 ms. The faster heartbeat was confirmed by the owner after loading the corrected firmware from commit `5fd9d4e`. The current application retains a nonblocking heartbeat while servicing the FPGA.

### Manual equivalent (diagnostics only)

Only after ELF SRAM range verification, with the qualified entry address (0x20000000 for the initial ELF; use the actual entry with Thumb bit cleared for a different ELF):

~~~sh
openocd \
    -f /usr/share/openocd/scripts/interface/ftdi/ft232h-module-swd.cfg \
    -f /usr/share/openocd/scripts/target/rp2040.cfg \
    -c "adapter speed 1000" \
    -c "init; reset halt; targets rp2040.core0; load_image rp2040_bringup.elf 0 elf; verify_image rp2040_bringup.elf 0 elf; resume 0x20000000; shutdown"
~~~

Do not use OpenOCD program, flash write/erase or a flash-linked image. Reset/power loss discards SRAM firmware; factory boot is expected on power cycle.

## 7. Critical timer workaround

First application ran from SRAM but the LED stayed on. SWD reported PC 0x20000c2c and MSP 0x20041fb8. Disassembly located PC in sleep_until(), reading TIMERAWH. The shared hardware timer can pause when either core is debug-halted. After reset halt, core 1 may remain halted while core 0 executes. The live write of 0x02 to DBGPAUSE restored the LED heartbeat.

| Register | Address |
| --- | --- |
| TIMERAWH | 0x40054024 |
| TIMERAWL | 0x40054028 |
| DBGPAUSE | 0x4005402c |
| PAUSE | 0x40054030 |

DBGPAUSE bit 1 controls core 0 pause; bit 2 controls core 1 pause. Both implemented bits default to enabled. A pre-start loader write did not work because SDK startup resets TIMER. The physically successful fix runs after SDK initialisation, in main(), before sleep:

~~~c
#include "hardware/address_mapped.h"
#include "hardware/structs/timer.h"

/* After SDK startup: preserve core 0 pause, disable core 1 pause. */
hw_clear_bits(&timer_hw->dbgpause, TIMER_DBGPAUSE_DBG1_BITS);
~~~

Keep this policy in RP2040-specific initialisation when reorganising the application. Revisit for true multicore operation. Do not reintroduce the premature loader write.

For an LED stuck on, inspect live CPU state without resetting:

~~~sh
openocd \
    -f /usr/share/openocd/scripts/interface/ftdi/ft232h-module-swd.cfg \
    -f /usr/share/openocd/scripts/target/rp2040.cfg \
    -c "adapter speed 1000" \
    -c "init; targets rp2040.core0; halt; reg; mdw 0x4005402C; resume; shutdown"
~~~

On devel, resolve observed PC with the exact ELF that was loaded:

~~~sh
arm-none-eabi-addr2line -a -f -C -i \
    -e rp2040/build/rp2040_bringup.elf 0x20000c2c
arm-none-eabi-objdump -d -S rp2040/build/rp2040_bringup.elf
~~~

The example address belongs to the original build, not every revision. A PC at 0x100xxxxx suggests flash code; 0x200xxxxx suggests SRAM; identify actual symbols. Do not confuse a debugger register naming error (reg xpsr was rejected by this OpenOCD version) with a CPU fault. Use reg for full register listing.

## 8. Factory flash preservation and evidence

The schematic specifies W25Q16, but SWD probe on the actual board detected W25Q64FV/JV (JEDEC EF 40 17), 8,388,608 bytes at 0x10000000. Two independent full reads matched. Backups retained on Tray in `~/Projects/chip_design/fpga-backups/`:
- qmtech-rp2040-original.bin
- qmtech-rp2040-original-copy.bin

Expected SHA-256 for both:
`8aec8f07bfc3d9482c2dd90df6e0a66cafbcc6261e3235cfd2f8b07bb07c10bb`

Read-only preservation recheck (interrupts running SRAM firmware; schedule after heartbeat observation). Use a new timestamped filename and never overwrite an original:

~~~sh
cd "$HOME/Projects/chip_design/fpga-backups"
sha256sum qmtech-rp2040-original.bin qmtech-rp2040-original-copy.bin
cmp qmtech-rp2040-original.bin qmtech-rp2040-original-copy.bin
dump="qmtech-rp2040-recheck-$(date +%Y%m%d-%H%M%S).bin"
test ! -e "$dump" &&
openocd \
    -f /usr/share/openocd/scripts/interface/ftdi/ft232h-module-swd.cfg \
    -f /usr/share/openocd/scripts/target/rp2040.cfg \
    -c "adapter speed 1000" \
    -c "init; reset halt; flash banks; flash probe 0; flash info 0; flash read_bank 0 $dump 0 0x800000; shutdown" &&
stat -c '%n %s' "$dump" &&
sha256sum "$dump" &&
cmp qmtech-rp2040-original.bin "$dump"
~~~

Check flash geometry, exact 8388608-byte size and matching hash; if mismatch, stop and investigate, do not restore automatically. Protect verified originals with chmod a-w. Restore is not qualified. No persistent firmware update is authorised during the development preservation phase. Power cycle to restart the factory firmware when desired.

Record source revision, SDK commit/compiler version, ELF hash, loader hash, OpenOCD output, physical observation and checksum comparison for each qualification. At the time of this document the 200 ms heartbeat passed; post-test flash checksum and factory cold boot recheck are pending.

## 9. Related documents

- [Firmware README](../rp2040/README.md)
- [RP2040 pin mapping](hardware/qmtech-cyclone-v/rp2040-interface.md)
- [USB host power](hardware/qmtech-cyclone-v/usb-host-power.md)
- [Cyclone V workflow](cyclone-v-workflow.md)
- [Repository layout](multi-fpga-layout.md)
