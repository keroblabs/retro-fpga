# Standalone RP2040 firmware

This is the native Raspberry Pi Pico SDK firmware track of retro-fpga.
The target does not link TimaOS or the host emulator and does not need
Verilator or Quartus to build.
TimaOS remains an independent development track; it is not a dependency
of the FPGA bring-up. `rp2040_bringup` keeps the GPIO25 heartbeat and
serves the FPGA bootstrap over GPIO4–7. On a coordinated boot it sets
the paddles to 128, 128, 128, 128, clears the buttons, and streams the
pinned project Apple ROM with all external slots blank by default. It uses
native USB hub/keyboard/mouse/gamepad after the ROM download by default,
and does not use FPGA DMA or send keyboard input during boot.

See the [firmware design and bring-up guide](../docs/rp2040-firmware/readme.md)
and the [SWD transfer and backup workflow](../docs/rp2040-workflow.md).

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

For a **headless smoke test only** (no keyboard RX), from the retro-fpga root:

```sh
cmake -S rp2040 -B rp2040/build -DCMAKE_BUILD_TYPE=Debug \
    -DPICO_SDK_PATH="$PICO_SDK_PATH" -DRP2040_ENABLE_KEYBOARD_UART=OFF \
    -DRP2040_ENABLE_USB_HOST=OFF -DRP2040_ENABLE_ETHERNET=OFF
cmake --build rp2040/build --parallel 4
arm-none-eabi-size rp2040/build/rp2040_bringup.elf
arm-none-eabi-readelf -h -lW rp2040/build/rp2040_bringup.elf
```

The SDK board header is `boards/qmtech_rp2040.h` and records the
actual detected 8 MiB flash. This target is linked using the SDK
`no_flash` configuration: the ELF is intended to run entirely in SRAM.
The build produces a linker map and generates its ROM artifacts under
`build/generated` (ignored). It requires Python 3.8+ on the build host;
no assembler or external ROM download is needed for that default. The firmware keeps one
57,363-byte const payload in SRAM and uses a 64-byte keyboard queue and a
4 KiB core-0 stack reservation in the USB build (2 KiB headless/UART). There are no dynamic allocations in the
application. The map and `readelf` output describe the complete SDK and
application memory footprint.


## Integrated Apple IIe USB hub, keyboard, mouse and gamepad

Use the branch-matched FPGA bitstream (new SPI CPU-reset selector 17) and
SRAM firmware. Initialise the TinyUSB submodule in the SDK checkout:

```sh
git -C "$PICO_SDK_PATH" submodule update --init lib/tinyusb lib/lwip
cmake -S rp2040 -B rp2040/build/usb-apple -DCMAKE_BUILD_TYPE=Debug \
    -DPICO_SDK_PATH="$PICO_SDK_PATH" -DRP2040_BUILD_USB_HOST_TEST=OFF \
    -DRP2040_ENABLE_USB_HOST=ON -DRP2040_ENABLE_KEYBOARD_UART=OFF \
    -DRP2040_ENABLE_SDCARD_ROM=ON
cmake --build rp2040/build/usb-apple --parallel 4
```

Use `RP2040_ENABLE_SDCARD_ROM=OFF` and `RP2040_ENABLE_CLOCK_ROM=OFF` for BASIC without external slots.
The normal Ethernet build includes the Slot 4 [Clock Card](../docs/rp2040-firmware/clock-card.md).
The SD profile requires the existing XA assembler tooling. Keep GPIO3
as the FPGA hard reset; do not wire a second reset GPIO. The native host
has external VBUS and supports a directly connected HID device or one
externally powered USB hub (four non-hub device addresses, six HID
interfaces). The Tecknet receiver and a standalone boot mouse may coexist
with a Logitech F310 in DirectInput mode (046d:c216). USB-specific UART
logging is disabled in the integrated image; the Ethernet branch uses GPIO16
TX for network diagnostics at 115200 baud. The standalone USB diagnostic
target provides per-device keyboard/mouse/gamepad UART logs and the integrated
image exposes counters and the last decoded mouse/gamepad state via SWD.

All four paddles start centered (128) and are driven only by the gamepad.
LB/RB are SW0/SW1, OR'ed with keyboard left/right Alt. Mouse reports are
captured independently and no longer drive the game port; Slot 5 mouse-card
transport is not implemented by this firmware. Caps Lock starts ON
(software state; no physical Caps Lock LED synchronization).
The existing keyboard layout, Ctrl letters, arrows, Escape, AKD and reset
shortcuts are unchanged; Win+J/Win+P are retired.
See [input controls and test procedure](../docs/rp2040-firmware/04-keyboard-paddles.md#native-usb-input)
for full mapping and hardware acceptance steps.

## Ethernet E1–E6 (experimental)

See the [Ethernet bring-up and SPI1 ABI](../docs/rp2040-firmware/ethernet.md).
Initialise the SDK's `lib/lwip` submodule as well as TinyUSB; Ethernet is ON
by default for the normal Apple target. After DHCP, connect from the trusted
LAN using `telnet <LAN address> 23`: `help`, `status`, `version`, `uptime`,
`reset` (CPU only) and `quit`. The status command also shows UTC from
NTP once acquired. Configure `-DRP2040_NTP_SERVER=hostname-or-ip` to
override the DNS fallback (`pool.ntp.org`); DHCP NTP servers are preferred.
The console is unauthenticated and unencrypted;
never expose it to untrusted networks. Set `-DRP2040_ENABLE_ETHERNET=OFF`
for the original non-network firmware profile.

## Native USB host test (QMTECH, experimental)

The optional `RP2040_BUILD_USB_HOST_TEST=ON` profile builds
`rp2040_usb_host_test.elf`, a standalone SRAM-only diagnostic in this
same SDK project. It replaces the experimental PIO USB design in
`../rp2040-usb-host-test/` (retained for reference only).
It uses the RP2040 dedicated USB_DP/USB_DM pins at J4 in **fixed host mode**
(TinyUSB root port 0), not PIO, and the SDK's pinned TinyUSB submodule.
No Apple ROM, FPGA SPI/reset service, Hobbytronics GPIO18 RX, USB CDC,
or background flash programming is included. The diagnostic image is separate from the integrated Apple target. It shares
the hub and HID callbacks with the integrated image: one externally powered
hub, boot keyboard/mouse and the captured F310 DirectInput descriptor. General
report-protocol HID decoding is outside this scope.

### Build on devel

From the repository root, reuse the exact qualified SDK and toolchain:

```sh
export PICO_SDK_PATH="$HOME/Tools/pico-sdk-2.2.0"
export PICO_TOOLCHAIN_PATH="$HOME/Tools/gcc_toolchain_arm"
export PATH="$PICO_TOOLCHAIN_PATH/bin:$PATH"
git -C "$PICO_SDK_PATH" submodule update --init --depth 1 lib/tinyusb
cmake -S rp2040 -B rp2040/build/native-usb -DCMAKE_BUILD_TYPE=Debug \
    -DPICO_SDK_PATH="$PICO_SDK_PATH" \
    -DPICO_TOOLCHAIN_PATH="$PICO_TOOLCHAIN_PATH" \
    -DRP2040_BUILD_USB_HOST_TEST=ON \
    -DRP2040_ENABLE_KEYBOARD_UART=OFF &&
cmake --build rp2040/build/native-usb --parallel 4
arm-none-eabi-size rp2040/build/native-usb/rp2040_usb_host_test.elf
arm-none-eabi-readelf -h -lW rp2040/build/native-usb/rp2040_usb_host_test.elf
```

Use a fresh build directory. Do not switch TinyUSB to master. Inspect
all ELF LOAD ranges as described in the [existing workflow](../docs/rp2040-workflow.md).
Copy this ELF and `scripts/program-rp2040.sh` to Tray using the established
SCP/checksum workflow. Load using `bash program-rp2040.sh --sram rp2040_usb_host_test.elf`.
The FPGA will not boot the Apple ROM while this diagnostic is running;
reload the regular bring-up ELF when done.

### Hub enumeration trace

For a hub that detects attachment but never mounts downstream HID, use a
fresh standalone build directory with the same SDK/toolchain options above
and add `-DRP2040_USB_HOST_TRACE=ON`:

```sh
cmake -S rp2040 -B rp2040/build/native-usb-trace -DCMAKE_BUILD_TYPE=Debug \
    -DPICO_SDK_PATH="$PICO_SDK_PATH" \
    -DPICO_TOOLCHAIN_PATH="$PICO_TOOLCHAIN_PATH" \
    -DRP2040_BUILD_USB_HOST_TEST=ON -DRP2040_USB_HOST_TRACE=ON \
    -DRP2040_ENABLE_KEYBOARD_UART=OFF
cmake --build rp2040/build/native-usb-trace --parallel 4
```

This enables TinyUSB 0.18 level-2 host/class logs through UART0 GP16/GP17
at 115200 8N1. It preserves the normal integrated image and uses a 16 KiB
nonblocking log ring. Controller IRQ log fragments are counted but not
formatted in IRQ context. Periodic `[HUB]`, `[USB]`, `[REG]`, and
`[TRACE]` summaries continue even when no HID interface mounts. HUB
`usb_configured=1` means standard USB SET_CONFIGURATION completed; the
TinyUSB "HUB address = ... is mounted" line confirms its class configuration
finished. A nonzero dropped/truncated fragment count means the trace may
be incomplete.

Capture the UART from startup with no USB device. First plug the stable,
powered hub alone and wait 10 seconds; then plug the keyboard into a
downstream port and wait another 10 seconds. On a fresh run capture the
direct-connected keyboard as a known-good comparison. Leave the gamepad
and mouse disconnected until hub + keyboard works. Do not continue if the
board power or USB supply flickers; use the verified power arrangement in
the wiring notes. Send the entire log, including the startup [TRACE] line.

### F310 interrupt endpoint experiment

With the trace build, cold boot with the Logitech F310 in D mode connected
directly (no hub). Capture the `[EPREG]` lines before/after the first IN request
and periodically while moving a stick. These report native hardware endpoint
address, endpoint control and buffer control registers, not HID instance IDs.

As a separate A/B experiment, configure the same diagnostic with
`-DRP2040_USB_HOST_F310_IN_ONLY=ON`, rebuild and cold boot again. Only the
validated F310's idle interrupt OUT hardware poller (EP 02) is disabled,
before its first IN request. The `[F310-TEST]` line confirms whether it was
disabled. No report format or mapping changes are made. This is not a
production fix; the normal trace remains observational and the integrated
firmware is unaffected. Explicitly set the experiment option to OFF to
restore normal behaviour in a reused build directory.

A second, independent experiment matches the Linux usbmon capture:
`-DRP2040_USB_HOST_F310_IN_ONLY=OFF -DRP2040_USB_HOST_F310_8BYTE=ON`.
This uses TinyUSB's application interrupt-transfer callback for the validated
F310 only, requesting 8 bytes rather than the endpoint maximum of 32.
The hardware endpoint descriptor remains unchanged. The `[F310-8]` line
and TinyUSB queue trace confirm the request size. Report decoding is unchanged;
any failed completion which reaches the callback schedules a retry. The old
RP2040 HCD does not report CRC/overflow errors as failed completions, so this
experiment is not a fix for a stuck hardware transfer. Do not force abort
through the unimplemented HCD abort function. Set the option OFF for baseline.

For the direct-connected F310 only, a further opt-in test
(`-DRP2040_USB_HOST_F310_RECOVERY=ON`) clears the CRC/overflow flags once
while the first IN transfer remains pending. At the next periodic diagnostic,
if still pending, it briefly disables the IN hardware poller for 2 ms, clears
the two flags, and reenables the poller. The HCD-owned buffer and DATA PID
are not changed and no completion is fabricated. `[F310-REC]` lines show
both actions; subsequent register snapshots reveal whether the flags recur
or a report arrives. The probe is bounded to two actions per mount, refuses
to run when a hub or another device is present, and is not a production
error-recovery implementation. It can be used with either request length.

E5 tests initialization timing independently:
`-DRP2040_USB_HOST_F310_IN_ONLY=OFF -DRP2040_USB_HOST_F310_8BYTE=OFF -DRP2040_USB_HOST_F310_RECOVERY=OFF -DRP2040_USB_HOST_F310_SETTLE=ON`.
The first interrupt IN on the verified F310 is deferred for 100 ms after
configuration, without blocking TinyUSB task processing. Subsequent IN
requests and other devices are unchanged. `[F310-E5]` lines mark the delay
and first request. Repeat direct and behind the hub. E5 is diagnostic-only,
off by default, and does not patch TinyUSB or handle port reset/recovery.

### Wiring

* J4 USB data pair connects to the chip's USB PHY. The daughterboard does
  **not** provide USB VBUS or ID detection. Use the previously qualified
  externally powered adapter; follow the [USB power notes](../docs/hardware/qmtech-cyclone-v/usb-host-power.md).
  Confirm 5 V VBUS, common ground, proper protection and no backfeed.
* Optional UART0 diagnostics: RP2040 GPIO16 (J1 TMS) TX to the adapter RX,
  GPIO17 (J1 TDI) RX to adapter TX only if needed, common ground,
  115200 8N1, 3.3 V logic. Leave GPIO18 unconfigured. Disconnect/isolate
  the daughterboard J1 JTAG wiring before using GPIO16/17; use JP4 SWD.
* GPIO25 D1 is the diagnostic LED. No serial adapter is required for the LED.

| stage | LED pattern | Meaning |
| --- | --- | --- |
| 0 | 100 ms ON / 100 ms OFF | host initialized; no device attached |
| 1 | 1800 ms ON / 200 ms OFF | attach detected; waiting for supported HID enumeration |
| 2 | 200 ms ON / 1800 ms OFF | host init failed, or no supported HID mounted after 8 s |
| 3 | 1000 ms ON / 1000 ms OFF | supported HID interface mounted; no valid report yet |
| 4 | 400 ms ON / 400 ms OFF | at least one valid HID report received |

On root unplug, return to stage 0. Unplugging one downstream device must not
reset the LED to stage 0 while the hub is attached. Reconnect and retest. Type A, arrows,
and left/right Alt, Shift, Ctrl; compare press and release lines.
UART logging is bounded/nonblocking and drops complete lines on overflow;
the SWD counters remain authoritative. Use the unstripped ELF symbol
`usb_host_diag` to inspect initialization, root connection, attach/detach events, device/HID
mounts, active keyboards/mice/gamepads, raw report bytes/length, last VID/PID,
modifiers, keys, independent mouse and gamepad snapshots, poll retries,
and dropped lines. Read the raw snapshot only with matching even
`report_seq` values before/after it. The LED reports observed test stages,
not enumeration success for general USB devices. Hardware execution has
not yet been qualified.

## Direct SD boot

To download the SD boot/ProDOS driver in slot 7, build a separate SRAM ELF
from the repository root. This profile uses a native C compiler (`gcc` on
Fedora) for the bundled XA assembler in addition to the Arm cross-toolchain.

```sh
cmake -S rp2040 -B rp2040/build/direct-sd -DCMAKE_BUILD_TYPE=Debug \
    -DPICO_SDK_PATH="$PICO_SDK_PATH" -DRP2040_ENABLE_SDCARD_ROM=ON \
    -DRP2040_ENABLE_KEYBOARD_UART=ON -DRP2040_ENABLE_USB_HOST=OFF -DRP2040_ENABLE_ETHERNET=OFF
cmake --build rp2040/build/direct-sd --parallel 4
```

Confirm the generated manifest shows slot `7`, and use the matching FPGA
bitstream and [Fedora-prepared card](../rtl/apple_fpga/rtl_fpga/sdcard/sdcard-fedora.md).
Follow the regular SRAM ELF validation and loading procedure below. The boot
download envelope, keyboard and paddle service are unchanged. Once the ROMs
are loaded, the Apple CPU boots ProDOS directly from the FPGA's SD controller;
the RP2040 has no SD relay, FAT driver, or disk command handler.

## Automatic FPGA reset and SPI clock

Use the matching [Cyclone V bitstream](../quartus/cyclonev/apple_iie/README.md)
and RP2040 SRAM ELF. The reset signal already runs from RP2040 GPIO3 through
J2/U6 pin 43 to FPGA ball R9. It is separate from the physical KEY1 button.
When the RP2040 GPIO pad is at its reset defaults, its pull-down holds this
input low. On startup the firmware actively holds reset low for at least 10 ms
and until SPI and the boot service are initialized. It then drives GPIO3 high
and leaves SPI idle for another 10 ms. The FPGA gates Apple reset release on
PLL lock and four master clocks.

This should eliminate holding KEY1 for a normal SRAM load or RP2040 restart:
even if the FPGA ran during the load, the startup pulse resets its mailbox and
starts a fresh Apple boot. Load the FPGA first, then load and resume the RP2040
with KEY1 released. The pulse cannot occur before the ELF runs if the loader
does not reset GPIO3; it is not a guarantee of reset throughout every loader
or BOOTSEL path. An older ELF that does not drive GPIO3 high cannot release
the new FPGA build. Use the matched pair and confirm on Tray.

PIO1 drives GPIO6 SCK at **2 MHz nominal** by default. The independent FPGA
master clock remains nominally 50.35 MHz. If needed for diagnosis, build with
`-DRP2040_SPI_HZ=250000` or `-DRP2040_SPI_HZ=100000`. Use a scope or logic
analyzer to qualify the physical 2 MHz link before treating it as verified.

### Future flash boot

The current `no_flash` ELF is SRAM-only. Persistent RP2040 boot requires a
separate flash-linked build and a qualified programming/recovery procedure;
do not write the SRAM ELF to flash. A flash build would run the same GPIO3
reset and SPI initialization on each boot, with no host loader or probe.
The firmware holds GPIO3 high after release, so a later-configuring FPGA
does not need to catch a pulse. It can start after configuration and PLL
lock, then request the Apple ROM over SPI. To boot on power-up with neither
programmer attached, the Cyclone V also needs its matching persistent
configuration. Cold boot of this pair has not been verified.

## Keyboard and physical bring-up (Tray)

Keyboard RX is **off in the default build**. For the Hobbytronics setup,
connect its 3.3 V-compatible TX to RP2040 **GPIO18**, with common ground.
GPIO17 is unused and can be left disconnected. GPIO18 is UART0 CTS, not
UART0 RX, so the keyboard build uses a receive-only PIO state machine
at 9600 baud, 8N1. GPIO18 is also daughterboard J1 TDO: do not use that
JTAG connection while sharing the pin with the keyboard. See the
[keyboard wiring and qualification procedure](../docs/rp2040-firmware/04-keyboard-paddles.md).

After wiring qualification, follow the [GPIO18-enabled build](../docs/rp2040-workflow.md#3-repository-and-build)
and [Tray load](../docs/rp2040-workflow.md#6-download-to-tray-and-execute-normal-cycle).
The steps copy the compiled keyboard-enabled ELF directly. Do not copy the
headless build or the legacy `tray-gpio18` ELF. The [recovery bundle](../docs/rp2040-firmware/04-keyboard-paddles.md#optional-recovery-bundle)
is only for diagnostics and is not required for normal loads.

`RP2040_KEYBOARD_BAUD` can be set if the measured baud differs.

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

Use the [staged hardware checklist](../docs/rp2040-firmware/05-verification-bringup.md).
Look for `1ST BOOT - WAIT` after the startup pulse releases reset. Inspect `rp2040_firmware.diag`,
`rp2040_firmware.iomem`, and `rp2040_firmware.keyboard` over SWD for frame
counts, progress, errors and queue statistics. `APP_DOWNLOAD_COMPLETE`
means the FPGA CPU consumed the stream, not that it reached BASIC.
If the firmware faults or either processor resets unexpectedly, reset
both before retrying. Do not resume a partial stream or reprogram flash.

If the BASIC prompt appears but typing is ignored, run the
[live SWD keyboard probe](../docs/rp2040-firmware/04-keyboard-paddles.md#diagnose-a-running-board-without-reloading-it)
before resetting or reloading. It separates serial reception from FPGA latch delivery.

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
pause bits. Apply the correction from `board_init()` after `main()` starts, using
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

The LED-only baseline's revised post-SDK timer correction and 200 ms on,
200 ms off heartbeat were physically confirmed by the owner. The current
firmware keeps the same timer fix and a nonblocking heartbeat.

## Host verification and ROM tooling

From the repository root, run the generator, reference parity, and portable
firmware tests without Pico SDK:

```sh
cmake -S rp2040/tests -B rp2040/build/host-tests
cmake --build rp2040/build/host-tests --parallel 4
ctest --test-dir rp2040/build/host-tests --output-on-failure
```

For real FPGA SPI, boot and BASIC tests, see the
[Verilator commands and measured reference](../docs/rp2040-firmware/05-verification-bringup.md).
To exercise the assembled SPI and GPIO18 PIO programs in CTest, set
`RP2040_TEST_SPI_PIO_HEADER` and `RP2040_TEST_KEYBOARD_PIO_HEADER` to the
generated headers from the Pico build (the keyboard check needs the enabled ELF).
For a non-writing ROM asset check use `prepare_rom.py --check` with the
same `--out-dir` and inputs as generation. The host-side `with-slots` profile
accepts `--slot N=BIN` for validated, zero-padded binary slot images. The
direct-SD build uses this input for its generated slot-7 ROM; the default
build still uses `basic-no-slots`. To verify SD ROM packing against the
C reference stream, set `RP2040_ENABLE_SDCARD_ROM=ON` on a separate host-test
build as well. Neither profile adds any RP2040 HDD services.

## Hardware references

- [RP2040 interface](../docs/hardware/qmtech-cyclone-v/rp2040-interface.md)
- [USB host power](../docs/hardware/qmtech-cyclone-v/usb-host-power.md)
- [Pico SDK documentation](https://www.raspberrypi.com/documentation/microcontrollers/c_sdk.html)
- [Verification record](../docs/rp2040-firmware/05-verification-bringup.md#acceptance-record)


