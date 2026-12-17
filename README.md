# retro-fpga

This multi-FPGA repository preserves the original Apple CPLD Emulator's Git history and verified RTL.

- `rtl/`: project-specific FPGA/CPLD logic and standalone RTL verification; board diagnostics; generated RTL build outputs under ignored rtl/build.
- `rp2040/`: native Pico SDK firmware for the Apple IIe bootstrap, keyboard and paddles.
- `timaos_v45/`: independent embedded firmware foundation.
- `host_common/`: shared host-side system, framework, drivers, graphics and SDL code.
- `emulators/`: machine-local hosted tools, emulator, target firmware, applications, disk images and assembler.
- Root `scripts/`, `quartus/`, `tools/`, `cmake/`, `tests/`, `docs/`: platform support, toolchains and historical evidence.

## Apple IIe workflow: edit, build, and test on Tray

This is the normal development cycle for the QMTECH Cyclone V `5CEFA5F23I7` and its RP2040 daughterboard, with the Hobbytronics keyboard on GPIO18. **Load both devices into SRAM only. Leave both factory flash images untouched.** Work on **devel**; the FPGA build runs on **devel-rtl** over SSH. **Tray** pulls the artifacts and runs the two hardware loaders. No bundle, probe, or build tools are needed on Tray for a normal load; it needs openFPGALoader, OpenOCD, Python 3, and SCP access to both Cups.

### 1. Edit on devel

- **FPGA:** Edit the [production RTL](rtl/apple_fpga/rtl_fpga) or the [Apple IIe Quartus project](quartus/cyclonev/apple_iie). If you add an RTL source, add it to the [QSF source list](quartus/cyclonev/apple_iie/apple_iie.qsf) and track it in Git. The remote build sends the current contents of tracked paths, including local edits, but skips untracked files. No push is needed to test local edits.
- **Firmware:** Edit the [RP2040 sources](rp2040/source) or [firmware build settings](rp2040/CMakeLists.txt). Keep reset, pin assignments and the SPI mailbox protocol compatible across the two devices.
- From the repository root, check `git status --short --branch` and `git diff --check`. Record the commit and any local changes so the two images can be traced to the same source. If updating the branch before editing, use `git pull --ff-only` and stop if it fails.

### 2. Build and verify both images on devel

**FPGA:** Run the pin/constraint preflight, then build the Apple IIe project on devel-rtl:

```sh
python3 -B tests/test_apple_iie_quartus.py
bash scripts/build-cyclonev.sh apple_iie 5CEFA5F23I7
```

On success, record the exact remote `artifacts` directory from the printed **On the Tray** command. Review the pin report, PLL clock, timing report and RBF checksum in the printed local **Build artifacts** directory. In particular, check that the reset input `KEY1_RP2040_N` is on R9 for the GPIO3 connection. A successful fit does not by itself establish timing closure. Stop on failure; do not load an older RBF as a substitute.

**RP2040:** Build the keyboard-enabled SRAM ELF. Set the SDK and compiler paths to the installed locations on devel if they differ:

```sh
export PICO_SDK_PATH="$HOME/Tools/pico-sdk-2.2.0"
export PICO_TOOLCHAIN_PATH="$HOME/Tools/gcc_toolchain_arm"
export PATH="$PICO_TOOLCHAIN_PATH/bin:$PATH"

FW_BUILD=rp2040/build/auto-reset-2mhz
cmake -S rp2040 -B "$FW_BUILD" \
	-DCMAKE_BUILD_TYPE=Debug \
	-DPICO_SDK_PATH="$PICO_SDK_PATH" \
	-DPICO_TOOLCHAIN_PATH="$PICO_TOOLCHAIN_PATH" \
	-DRP2040_ENABLE_KEYBOARD_UART=ON \
    -DRP2040_ENABLE_SDCARD_ROM=ON \
	-DRP2040_KEYBOARD_BAUD=9600 \
	-DRP2040_SPI_HZ=2000000 &&
	cmake --build "$FW_BUILD" --parallel 4 &&
	arm-none-eabi-readelf -h -lW "$FW_BUILD/rp2040_bringup.elf" &&
	sha256sum "$FW_BUILD/rp2040_bringup.elf" scripts/program-cyclonev.sh scripts/program-rp2040.sh
```

Check that the ELF has a Thumb entry and all LOAD ranges are in RP2040 SRAM (0x20000000–0x20041fff). Keep the printed SHA-256 values for Tray. **Do not copy the default, keyboard-disabled ELF:** it can reach Applesoft just as quickly, but it does not listen on GPIO18.

### 3. Copy and load on Tray, FPGA first

Use the prewired FT232H adapters: **core-board J1 for FPGA JTAG** and **daughterboard JP4 for RP2040 SWD**. The daughterboard's J1 TDO shares GPIO18 with the keyboard; do not use that JTAG header. Use 3.3 V logic, common ground and independent board power. Only the intended adapter should be connected over USB on Tray during each load. Keep the board powered between the two loads; switch the host-side USB connection, not the target wiring. Power off before changing any target wiring.

On Tray, copy the exact ELF and both loaders into a fresh directory. Adjust `DEVEL_REPO` if your checkout on devel is elsewhere:

```sh
DEVEL_REPO=/home/marcio/Projects/emulators/retro-fpga
mkdir -p "$HOME/Tools/fpga" &&
	run=$(mktemp -d "$HOME/Tools/fpga/apple-iie.XXXXXX") &&
	cd "$run" &&
	scp "marcio@devel:$DEVEL_REPO/scripts/program-cyclonev.sh" . &&
	scp "marcio@devel:$DEVEL_REPO/scripts/program-rp2040.sh" . &&
	scp "marcio@devel:$DEVEL_REPO/rp2040/build/auto-reset-2mhz/rp2040_bringup.elf" rp2040-gpio18.elf &&
	sha256sum rp2040-gpio18.elf program-cyclonev.sh program-rp2040.sh
```

Stop if copying fails or a hash differs from devel. With only the JTAG adapter connected to Tray, replace the example with the exact artifact directory from the current successful Quartus build:

```sh
REMOTE_ARTIFACTS=/home/marcio/rtl-build/src/cyclonev.REPLACE_ME/artifacts
bash ./program-cyclonev.sh --sram "$REMOTE_ARTIFACTS"
```

The FPGA loader fetches the RBF directly from devel-rtl, checks its checksum and JTAG target, and configures SRAM. If it fails, stop. After success, switch to the SWD adapter on Tray, **leave KEY1 released**, and run from the same directory:

```sh
bash ./program-rp2040.sh --sram rp2040-gpio18.elf
```

The RP2040 loader validates, loads, verifies, and starts the ELF. The firmware holds FPGA reset via GPIO3 for at least 10 ms, then releases it and keeps SPI idle for another 10 ms before polling at 2 MHz. The FPGA waits for PLL lock before releasing the Apple core. A monitor showing no signal before reset release is not a failure. Do not power-cycle after loading; it discards the SRAM images.

### 4. Check the result and repeat

Look for the RP2040 heartbeat and the Applesoft `]` prompt. Type `PRINT 2+3` on the Hobbytronics keyboard and check that it returns `5`. A prompt with no keyboard input usually warrants checking the ELF hash and the GPIO18 build option before changing wiring. No VGA signal after RP2040 startup is different from a screen stuck at `1ST BOOT - WAIT`: the latter means the FPGA ran its bootstrap. If the correct images are running and either symptom persists, use the optional [read-only boot and keyboard diagnostics](docs/rp2040-firmware/04-keyboard-paddles.md#diagnose-a-running-board-without-reloading-it).

| Change since the last run | What to rebuild and reload |
| --- | --- |
| Firmware only; FPGA interface unchanged | Rebuild and reload the RP2040 ELF. Keep the matching FPGA configuration already in SRAM. |
| RTL only; firmware interface unchanged | Rebuild and load the FPGA image, then reload the matching RP2040 ELF to start a fresh ROM transfer. No firmware rebuild is needed. |
| Both changed, or reset, pins, or protocol changed | Build both from the same source tree. Load the FPGA first, then the RP2040. |
| Power was lost | Reload both known-matching SRAM images, FPGA first. No rebuild is needed if the sources are unchanged. |

References for first-time setup or deeper checks: [Cyclone V tools and JTAG wiring](docs/cyclone-v-workflow.md), [Pico SDK and SWD wiring](docs/rp2040-workflow.md), and [verification and physical bring-up](docs/rp2040-firmware/05-verification-bringup.md).

For other targets, see [platform layout and migration acceptance](docs/multi-fpga-layout.md), [host build](docs/how-to-build.md), and [remote Cyclone V build details](docs/remote-cyclonev-build.md).
