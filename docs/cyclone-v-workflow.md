# Cyclone V development workflow — remote Quartus and volatile JTAG

**Scope:** QMTECH Cyclone V board, A5 F23 target, Quartus Prime Lite 25.1std.0 build 1129.  
**Build target used successfully:** 5CEFA5F23I7. Confirm physical marking before qualifying other designs; JTAG detects the die family/density, not package or speed grade.  
**Qualification:** owner reported successful Quartus LED counter build and SRAM programming on 2026-12-11 in the pre-reorganisation repository. Migrated remote-build/programmer mock tests passed; a fresh physical LED build from the reorganised tree is not recorded yet. The original configuration flash remains reserved until an approved working Apple IIe release.

## 1. Fedora Cups architecture

| Machine | Responsibility |
| --- | --- |
| devel | Git source, RTL, Verilator, emulator, verification and initiation of remote compilation |
| devel-rtl | Quartus map, fit, assembly, timing analysis, RBF conversion |
| Tray (physical host, hostname host) | USB FT232H JTAG, artifact retrieval, physical board and backups |

devel initiates SSH/rsync to devel-rtl for builds. Tray initiates SSH/SCP to Cups for scripts and artifacts. No Cup-to-Tray SSH, USB passthrough, IOMMU modification or Quartus installation on Tray is necessary. Use [RP2040 workflow](rp2040-workflow.md) for the separate MCU build.

## 2. One-time build setup

devel: Git, Bash, SSH client, rsync, coreutils, Python and the project's existing Verilator tools. devel-rtl: SSH server, Bash, rsync, coreutils and Quartus Prime Lite with Cyclone V device support. Existing installation is `~/Tools/intelFPGA_lite/25.1std`; installer staging is not the installed toolchain. The remote helper also recognises `~/intelFPGA_lite/25.1std`.

On devel-rtl:

~~~sh
export PATH="$HOME/Tools/intelFPGA_lite/25.1std/quartus/bin:$PATH"
quartus_sh --version
for tool in quartus_map quartus_fit quartus_asm quartus_sta quartus_cpf; do
    command -v "$tool" || break
done
df -h "$HOME"
~~~

Verify all tools and Cyclone V support. Use the established installed SDK/device files; do not re-download unnecessarily. Quartus reports 25.1std.0 build 1129 in the qualified environment. If installing afresh, use official Lite installer and matching device package, local QDZ directory in text installer; retain installer archive outside repository. Installation location and free space matter; a prior installation was blocked by a full synthesis Cup.

On devel, verify noninteractive access:

~~~sh
ssh -o BatchMode=yes devel-rtl 'hostname; df -h "$HOME"'
command -v rsync
~~~

On Tray separately verify SSH to both Cups:

~~~sh
ssh -o BatchMode=yes devel 'hostname'
ssh -o BatchMode=yes devel-rtl 'hostname'
~~~

The scripts default to synthesis alias devel-rtl; override RTL_BUILD_HOST on devel and Tray consistently if necessary.

## 3. Repository and design layout

Permanent repository `keroblabs/retro-fpga`; owner integration branch `multi-fpga-reorg`. Work on the branch assigned to the task. On devel, from repository root:

~~~sh
pwd
git status -sb
git branch --show-current
git pull --ff-only
git log -1 --oneline
~~~

Stop if pull fails. Do not overwrite active work or merge without owner approval. The build reads current working-tree contents, including modifications. New HDL explicitly listed in the QSF can be built before staging; keep other build inputs tracked. Add new sources to Git before sharing and record any dirty state.

| Path | Purpose |
| --- | --- |
| rtl/apple_fpga/rtl_single | Existing consolidated MAX II RTL reference |
| rtl/apple_fpga/rtl_archive | Imported historical FPGA design, reference only |
| rtl/apple_fpga/rtl_fpga | Reserved new Apple FPGA production RTL |
| rtl/apple_fpga/verification | Independent RTL tests |
| rtl/board_tests/led_test | Common board diagnostic RTL |
| quartus/cyclonev/led_test | QPF, QSF and SDC for LED diagnostic |
| scripts/build-cyclonev.sh | devel-side driver |
| scripts/remote-fit-cyclonev.sh | Synthesis-side helper streamed over SSH |
| scripts/program-cyclonev.sh | Standalone Tray loader |
| rtl/build/rtl-cyclonev/ | Ignored build results |

The active hosted Apple emulator still uses the CPLD RTL; the Cyclone V port is not complete. See [host build](how-to-build.md) for simulation. Maintain separate RTL verification and real hardware tests. Keep intelligence in RTL, not emulator-only compensations.

## 4. Project constraints and build

First known hardware diagnostic is led_test. Its 50 MHz input is PIN_M9, active-low LED1 PIN_V19, LED2 PIN_T20; all assigned 3.3-V LVTTL in the QSF. Unused pins input tri-stated. Counter bits 25 and 24 drive LEDs. Confirm board revision, I/O bank voltage, pin directions and all external interface ownership before loading other designs.

Each project under quartus/cyclonev/PROJECT needs tracked PROJECT.qpf, PROJECT.qsf and PROJECT.sdc, explicit relative RTL dependencies, one DEVICE assignment (exact part or __DEVICE__), top-level entity and output_files directory. The driver ships tracked files and explicitly declared HDL under the [allowed transfer roots](remote-cyclonev-build.md#build). New dependencies outside these paths need an explicit driver update, not an implicit assumption. Do not edit archived RTL to create production design.

Run on devel:

~~~sh
bash scripts/build-cyclonev.sh led_test 5CEFA5F23I7
~~~

For other approved projects replace led_test with project basename and specify the verified supported A5 F23 part. The script rejects unsupported part syntax. The build is isolated in a unique remote directory:

1. Create `~/rtl-build/src/cyclonev.XXXXXXXX/{input,artifacts}` on devel-rtl.
2. Transfer tracked inputs and explicitly declared HDL from the working tree via rsync; generate source hashes.
3. Substitute __DEVICE__ only in remote QSF copy, verify exact device.
4. Run quartus_map, quartus_fit, quartus_asm and quartus_sta.
5. Convert SOF using quartus_cpf --option=bitstream_compression=off -c input.sof output.rbf.
6. Retain artifacts on synthesis Cup and pull results to devel.

Successful output prints both paths and the exact Tray programming command. Example from historical run: remote `/home/marcio/rtl-build/src/cyclonev.nmUekFe9/artifacts`. Never reuse the example for a new run; use the path from the current successful build. The local result now lives under `rtl/build/rtl-cyclonev/PROJECT_YYYYMMDD_HHMMSS.XXXXXXXX/`.

## 5. Build output and approval

| Artifact | Purpose |
| --- | --- |
| BUILD_SUCCESS | Project/device/board marker; tool completion only |
| program.rbf | Uncompressed volatile configuration image |
| program.rbf.sha256 | Transfer integrity |
| PROJECT.sof | Original Quartus SRAM object file |
| compile.log | Combined Quartus compile output |
| map.log, fit.log, asm.log, sta.log, conversion.log | Stage diagnostics |
| sources.sha256, toolchain.txt | Exact input hashes and toolchain versions |
| QPF/QSF/SDC, reports, summaries, pin files | Effective constraints, pinout, timing and fit evidence |

On devel set RESULT to the absolute local directory printed by this build:

~~~sh
RESULT=/absolute/path/to/current/build/artifacts
(cd "$RESULT" && sha256sum -c program.rbf.sha256 && cat BUILD_SUCCESS)
ls -lh "$RESULT"
~~~

Inspect reports before hardware loading: correct device and top; no failed fit; electrical and pin assignment review including clocks, bidirectional signals and unused pin behaviour; setup/hold and recovery/removal timing, clock constraints and unconstrained paths; intentional exceptions documented; review resource utilisation and warnings. BUILD_SUCCESS does not certify timing closure or safe hardware use. Never program a failed build or stale image. Remote failures still attempt to collect diagnostics; inspect stage logs and capacity before retry.

## 6. Tray setup and JTAG wiring

Verified adapter DAOKAI FT232H USB ID 0403:6014, openFPGALoader v1.0.0, cable ft232, board qmtechCycloneV_5ce523. Verify normal-user permissions and board support. The original USB-Blaster failed enumeration; no passthrough required.

~~~sh
lsusb -d 0403:6014
openFPGALoader --version
ls -l /usr/share/openFPGALoader/spiOverJtag_5ce523.rbf.gz
~~~

Power off and disconnect SWD harness before changing connections. Separate board power, common ground, 3.3 V logic. The tested harness connects the FT232H to core-board J1:

| FT232H | J1 pin | Signal |
| --- | --- | --- |
| AD0 | 1 | TCK |
| AD1 | 9 | TDI |
| AD2 | 3 | TDO |
| AD3 | 5 | TMS |
| GND | 10 | GND |

J1 pin 4 VREF was left unconnected in the qualified adapter arrangement; do not feed power from the FT232H. Confirm pin 1 orientation and ground. Use short wiring. See [hardware programmer evidence](hardware/qmtech-cyclone-v/programmer-setup-and-verification.md).

Detect:

~~~sh
openFPGALoader -c ft232 -b qmtechCycloneV_5ce523 \
    --freq 1000000 --detect
~~~

Expected one index 0, IDCODE 0x02b220dd, Altera Cyclone V 5CE*A5, IR length 10. Missing FTDI iSerialNumber warning occurred in successful tests. Detection tested at 1, 6, 10 (requested 12) and 30 MHz. Use the default 6 MHz programming flow, reduce frequency if communication fails; 30 MHz flash read matched but high-speed programming is not separately qualified.

### Selecting the correct FT232H when both programmers are attached

By default the standalone loaders enumerate FT232H adapters (USB ID
0403:6014) and probe each until the intended target responds. They never
retry a failed programming operation on another adapter. The FPGA probe
requires a single Cyclone V with IDCODE 0x02B220DD. The RP2040 probe requires
both expected SWD debug-port identities and successful core examination.
Each detection attempt has a 15-second timeout. No reset or image loading is
requested in detection mode.

Run both detection-only commands on Tray before programming:

~~~sh
unset FPGA_FTDI_PORT RP2040_FTDI_PORT
bash program-cyclonev.sh --detect
bash program-rp2040.sh --detect
~~~

Automatic detection still drives JTAG/SWD signals on each candidate, so only
use it with known compatible debug wiring and verify the hardware behavior.
Keep the cables connected to their intended targets while programming. If
there is more than one board of the same type, use an explicit port override.

For optional overrides, list the physical USB port paths and current device numbers:

~~~sh
for d in /sys/bus/usb/devices/*; do
    [[ -r "$d/idVendor" && -r "$d/idProduct" ]] || continue
    [[ $(<"$d/idVendor") == 0403 && $(<"$d/idProduct") == 6014 ]] || continue
    printf '%s  Bus %03d Device %03d\n' "${d##*/}" "$(cat "$d/busnum")" "$(cat "$d/devnum")"
done
~~~

Identify each adapter by unplugging/reconnecting it once and keeping it on
the same physical USB port. For example (replace these illustrative paths
with your actual paths), add to your Tray shell configuration:

~~~sh
export FPGA_FTDI_PORT=7-2.3
export RP2040_FTDI_PORT=7-2.4
~~~

The FPGA loader resolves the configured port to its current bus/device number
and passes `--busdev-num BUS:DEVICE` to openFPGALoader for both detection and
programming. The RP2040 loader passes its physical port to OpenOCD directly.
If an explicit port is configured, the loader probes only that port and
refuses to program if the intended target is absent. With no override,
USB device numbers and physical port assignments may change between runs.

## 7. Download and program volatile FPGA SRAM

Install/copy the standalone script on Tray from the same source revision as the build, not an old checkout. Use the actual devel repository path from pwd:

~~~sh
mkdir -p "$HOME/Tools/fpga"
cd "$HOME/Tools/fpga"
DEVEL_REPO=/absolute/path/to/retro-fpga
scp "marcio@devel:$DEVEL_REPO/scripts/program-cyclonev.sh" .
bash program-cyclonev.sh --detect
~~~

Stop if SCP/detection fails. Use the exact absolute remote artifact directory printed by the current successful build on devel (replace placeholder):

~~~sh
REMOTE_ARTIFACTS=/home/marcio/rtl-build/src/cyclonev.ABC123/artifacts
bash program-cyclonev.sh --sram "$REMOTE_ARTIFACTS"
~~~

This script itself initiates SCP directly from Tray to devel-rtl. It downloads BUILD_SUCCESS, program.rbf.sha256 and program.rbf into a unique local run directory under `~/fpga-programming/`; checks project/board/device and checksum; detects the expected single device; loads using openFPGALoader -m. Logs detect.log and program.log stay with the exact image.

Environment settings: RTL_BUILD_HOST (default devel-rtl), FPGA_JTAG_FREQ (default 6000000), FPGA_PROGRAM_DIR (default ~/fpga-programming). Example for conservative speed:

~~~sh
FPGA_JTAG_FREQ=1000000 bash program-cyclonev.sh --sram "$REMOTE_ARTIFACTS"
~~~

Manual equivalent only with already retrieved and approved program.rbf, matching checksum and correct JTAG target:

~~~sh
sha256sum -c program.rbf.sha256 &&
openFPGALoader -c ft232 -b qmtechCycloneV_5ce523 --freq 6000000 -m program.rbf
~~~

No -f option during normal volatile configuration. Do not use flash mode even though the loader implements an explicit experimental flash branch. Observe the physical result separately from loader success.

Expected LED diagnostic: LED1 approximately 0.745 Hz, LED2 approximately 1.49 Hz, two-bit counter cycling 00, 01, 10, 11 (active-low outputs). Owner confirmed this on the original build. On power cycle, SRAM configuration is lost and the factory VGA configuration should return. Cold boot preservation still requires recording in the current workflow.

## 8. Original configuration flash — preservation and read-only check

The verified SPI flash is Micron N25Q128_3V, JEDEC 0x20BA18, 128 Mbit (16 MiB). SPI bridge is temporarily loaded into FPGA SRAM for flash access; this displaces running FPGA logic but is not a flash write.

Existing backups on Tray under ~/Projects/chip_design/fpga-backups:
- qmtech-original.bin (6 MHz read)
- qmtech-original-30mhz.bin (30 MHz read)

Both exactly 16777216 bytes, cmp verified, chmod a-w applied. SHA-256:
`de664c639da929a809d784c4464d4da0bbb263efa00b32c8991f1b6e19e69f4e`

To verify originals and obtain a new read-only comparison after a test, first stop any operation relying on the current SRAM FPGA configuration:

~~~sh
cd "$HOME/Projects/chip_design/fpga-backups"
sha256sum qmtech-original.bin qmtech-original-30mhz.bin
cmp qmtech-original.bin qmtech-original-30mhz.bin
dump="qmtech-recheck-$(date +%Y%m%d-%H%M%S).bin"
test ! -e "$dump" &&
openFPGALoader -c ft232 -b qmtechCycloneV_5ce523 \
    --freq 6000000 --dump-flash --file-size 16777216 "$dump" &&
stat -c '%n %s' "$dump" &&
sha256sum "$dump" &&
cmp qmtech-original.bin "$dump"
~~~

Do not overwrite original backups. Check exact size and hash. On mismatch stop, preserve new evidence and investigate; no automatic restoration. Power cycle or reconfigure SRAM after the bridge operation.

**Persistent flash programming and recovery remain unqualified and outside this workflow.** The owner wishes to preserve the factory VGA pattern until a working Apple IIe release. Do not invoke --flash, --confirm-flash or direct flash write/erase. The [remote build reference](remote-cyclonev-build.md) documents experimental capability, not approval to use it. Raw flash backups are not RBF images; never rename them as such. A future approved persistent release needs verified mode straps, actual part, timing/pins, validated volatile image, recovery strategy, programming verification and autonomous cold boot evidence.

## 9. Troubleshooting and regression

On devel:

~~~sh
bash -n scripts/build-cyclonev.sh
bash -n scripts/remote-fit-cyclonev.sh
bash -n scripts/program-cyclonev.sh
bash tests/test_remote_cyclonev_build.sh
bash tests/test_program_cyclonev.sh
~~~

Mock tests do not prove Quartus timing, SSH setup or hardware success. Preserve real build and loader logs.

| Symptom | First check |
| --- | --- |
| SSH/rsync failure | Aliases, keys, BatchMode, devel-to-devel-rtl network, remote disk |
| Missing RTL | Check the local dependency error, explicit QSF paths and allowed transfer roots; check the transferred source hashes for older runs |
| Missing Quartus tool/device | Correct installation and Cyclone V package |
| Timing failure | STA reports/constraints, revise RTL; do not treat BUILD_SUCCESS as approval |
| SCP failure | Exact current remote artifact path, Tray SSH, current script revision |
| IDCODE mismatch | JTAG wiring/orientation, board power, 3.3 V and target identity |
| Checksum mismatch | Reject image; re-fetch from verified build |
| Loader passes but LEDs wrong | Review pinout, clock, active-low mapping and intended design |

## 10. Evidence and current status

Keep branch/commit and dirty-state record, exact part, tool versions, source hashes, effective QSF/SDC, compilation and timing/pin evidence, RBF checksum, Tray logs, physical observation and preservation/cold boot checks. The original successful remote LED build and physical count predate the tree migration; mock tests after migration passed. Run the normal build/program cycle from the new repository before marking migrated hardware workflow qualified. No new build/program command is executed merely by publishing this document.

Related: [remote Cyclone V implementation](remote-cyclonev-build.md), [hardware reference](hardware/qmtech-cyclone-v/hardware-reference.md), [pin mapping](hardware/qmtech-cyclone-v/fpga-pin-mapping.md), [configuration and boot](hardware/qmtech-cyclone-v/configuration-and-boot.md), [RP2040 workflow](rp2040-workflow.md).
