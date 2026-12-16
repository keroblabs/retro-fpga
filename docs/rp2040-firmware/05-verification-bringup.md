# 05 — Verification and physical bring-up

This is a test-first implementation and operator checklist. Existing Phase 6D acceptance (653/653 configured CTest executions, including 36/36 autonomous hardware CPU tests and 12 successful full-ROM boots) provides the baseline, not evidence for this new firmware, empty-slot image, GPIO driver or physical board. Do not claim any new test passed until the corresponding evidence exists. Run tests on devel where practical; actual hardware work on Tray only. The implementation can be split across small commits but no tickets are necessary.

## Gate A — Host-only ROM utilities (before target build)

Implement Python unit tests and a small portable C/C++ or Python parity harness. Check CLI failure behavior, deterministic files, hashes, no-slot profile, strict input size, source byte parity, blank slots, slot-3 exclusion, LC split, exact payload length and headers, END and no stale output after regeneration fails. Use synthetic data for future supported slot gathering, including negative tests for slot 0/3, duplicates, invalid file/oversize. Compare against existing rom_backing/rom_download_stream code with all slot buffers initialized to zero; avoid rom_firmware_init() which assembles slot 7.

Proposed command (create corresponding tests and ensure they run; not an existing command):

    python3 -m unittest discover -s rp2040/tests -p 'test_*.py'
    python3 rp2040/tools/prepare_rom.py --apple-header \
        emulators/apple_iie/emulator/onboard/apple2rom.h \
        --profile basic-no-slots --out-dir rp2040/build/generated
    sha256sum rp2040/build/generated/*.bin

Record generated manifest and identity of the exact system image, not a dump copied from a different revision.

## Gate B — Native firmware unit tests

Create independent CMake host test program (no Pico SDK) using the same production C modules and mocked GPIO/time/UART operations. Example intended commands, to be wired by implementation:

    cmake -S rp2040/tests -B rp2040/build/host-tests -DCMAKE_BUILD_TYPE=Debug
    cmake --build rp2040/build/host-tests --parallel 4
    ctest --test-dir rp2040/build/host-tests --output-on-failure

Warnings clean; enable address/undefined-behavior sanitizers on native tests where supported. Tests should be deterministic, no actual wall-clock sleeps. A fake pin-response source is permissible for this unit-test layer only. Test cases:

| Area | Required assertions |
| --- | --- |
| Bitbang | CS high idle, 5 CS-high rising edges, exactly 13 CS-low data rises and one trailing, MSB-first, MISO sampled before rising, configured minimum high/low/setup/hold, safe init and idle on return, bits decode to advertised 5 status + 8 data |
| Poll | Selector 5 non-destructive, data FF not sentinel, zero reserved flag bits, all 8 meaningful flag combinations |
| IOMEM receive | No selector 0 unless advertised pending; 0x00/FF valid bytes, no consumption/handler invocation from absent pending |
| IOMEM send | Free-before-write, wait-for-clear, immediate clear accepted, no duplicate send after delayed consumption, payload exact including zero and FF, single SPI owner |
| Command | 0x10 receives 60, valid image envelope, status error with zero length; unknown receives 55, no HDD registration; only one response stream |
| Timeout/reset | Idle no timeout; independent fake-time advance, delayed byte boundary, mid-frame or partial boot fault, no auto replay, coordinated restart begins from first byte |
| ROM | Generated array/manifest CRC and sizes; cursor emits each byte once, final END once, no OOB access |
| Keyboard | ASCII/case, CR/LF, BS, ordinary punctuation, unsupported sequences, ring wrap/full/error count, no write while latch pending, no duplicate key, idle keyboard backpressure not IOMEM timeout |
| Paddles | Exact ordered selectors 3/4/6/7 -> 80/80/C8/64; selector 8 -> 00; no selector 9–16 transactions |

## Gate C — Real RTL and actual production firmware in simulation (before hardware)

Reference existing [Phase 6D documentation](../../rtl/apple_fpga/rtl_fpga/INTEGRATION_VERIFICATION.md) and `rtl/apple_fpga/rtl_fpga/integration_verification/`. Baseline CMake supports INTEGRATION_HARDWARE_CPU=ON, INTEGRATION_CLOCK_HZ, CAS latency, refresh. The existing hardware_cpu.cpu_boot case proves the existing reference service only and currently assembles slot7 as part of its fixture. Preserve it unchanged as regression. Add separate no-slot firmware integration case(s) linked against the **same portable RP2040 modules and generated payload** used in target build. New cases should be selectable independently; do not run the full matrix after each tiny firmware edit.

Suggested baseline command from repo root (existing CTest names, use appropriate VERILATOR_ROOT):

    cmake -S rtl/apple_fpga/rtl_fpga/integration_verification \
      -B rp2040/build/rtl-baseline-50350 \
      -DINTEGRATION_HARDWARE_CPU=ON -DINTEGRATION_CLOCK_HZ=50350000 \
      -DINTEGRATION_CAS_LATENCY=2 -DINTEGRATION_REFI_NS=7812
    cmake --build rp2040/build/rtl-baseline-50350 --parallel 4
    ctest --test-dir rp2040/build/rtl-baseline-50350 -R '^hardware_cpu\.' --output-on-failure

Repeat targeted cases at 100700000 in a separate build directory. The physical default board top is 50350000; verify actual fitted profile. CTest case names for new firmware tests should be explicit e.g. firmware.spi_wire, firmware.iomem, firmware.boot_no_slots, firmware.basic_keyboard_paddles, firmware.reset_retry (proposed). Keep a bounded simulated time for each test, report runtime and first divergence. Run existing system SPI checks separately when helpful; see apple_system/verification/README.md. The one-hour baseline matrix is already accepted; re-run focused tests and expand matrix if RTL changes are separately approved.

### Pin adapter implementation

Use existing hardware CPU top (P65C816) with SDRAM model and VGA capture. Inject RP2040 GPIO/time operations so delay calls advance FPGA master edges and reads report actual spi_miso. Toggle actual spi_cs, spi_clk and spi_mosi; drive actual UART-byte input to the portable keyboard adapter. Time should follow the requested half-period and independent clocks; use fractional/integer accumulators, never sleep host process to model FPGA clocks. Drive both 50.35 and 100.7 MHz, exercise relative phase offsets and conservative timing. Observe pins and actual CPU/MMU/SDRAM operations for assertions. Tests may inspect internal RTL for diagnostics but must not use them to implement firmware flow control. Production driver must use only observed flags/data, same as physical board. No simulated shortcuts: no direct writes to SDRAM, no PC/vector forcing, no overriding pending flags, no impossible immediate ACK, no injecting key directly into Apple memory, no emulator software CPU in final gate.

Required test sequence:
1. Reset actual top. Observe bootstrap reset vector $FEE0, first instruction, disk-independent VGA waiting prompt and real command 0x10 (simulated CPU writes $C0F1). Confirm FPGA alone makes no progress absent service.
2. Run GPIO and command service at proposed bitrate using same payload as target. Score every byte consumed (including ACK, status/length, six headers, END total 57367) and all ROM physical writes to AUX15 exactly once in approved ranges (57344 total), correct data, slot-3 hole unchanged, all external slot regions transmitted zero where required, internal Apple ROM preserved. The existing reference test checks similar counts; compare actual firmware against it.
3. Verify restored mapping, handoff stub execution, one overlay release at $C046, correct read of downloaded reset vector $FA62 and first downloaded opcode; no firmware-issued DMA writes. Do **not** stop at reset vector: run actual original ROM through no-slot startup until interactive Applesoft prompt on actual VGA. If it stalls in monitor/slot scanning, isolate CPU/ROM/slot mapping with traces; no forcing PC or patching ROM.
4. Independently verify paddle writes before BOOT_DOWNLOAD ACK. Trace actual PDL strobe and D7 timing, all four channels and button defaults, both FPGA clock rates, reset defaults then configured values. Verify no readback assumption.
5. Provide UART fixture bytes for owner BASIC commands via production normalization/queue/mailer. Let actual ROM parse and echo, clear keyboard strobe and print to screen; observe VGA/text result (read captured pixels or actual text memory via test assertions, not generate fake text). Verify PRINT 2+3 = 5 and all four independent PRINT PDL(n) results; compare two repeated runs and record exact expected values per clock. Include real key ordering, CR and backspace.
6. Negative cases: no ROM image, wrong status/length/header, truncated stream, early END, missing consumption, key pending, SPI reset with CS asserted, independent FPGA reset midstream, coordinated restart. Bad envelope must not release overlay. Ensure firmware fault or bounded test watchdog, no automatic suffix replay or new command on partial stream. Confirm valid fresh coordinated attempt succeeds. Evidence must clearly distinguish simulated time from wall-clock runtime.

A wire-driven full boot at 250 kHz may require more simulated clocks than previous tests. Set realistic simulator deadline based on observed transfer time (proposed active service 120 s simulated cap; use tight test bounds around progress), run in optimized Verilator build, retain exact physical-time model. A faster simulation-only SPI rate is not sufficient evidence for the production rate. If runtime is high, use short directed pin tests at both rates, then full boot/basic on board-default clock first; other profile is still a required regression before claiming both profiles qualified. Do not silently skip Gate C. Preserve regression evidence.

## Gate D — Target build and pre-load inspection

On devel, use existing [RP2040 workflow](../rp2040-workflow.md). Verify branch/head and no stale artifacts (stop on failed git pull):

    git status -sb
    git branch --show-current
    git pull --ff-only
    git log -1 --oneline
    export PICO_SDK_PATH="$HOME/Tools/pico-sdk-2.2.0"
    export PICO_TOOLCHAIN_PATH="$HOME/Tools/gcc_toolchain_arm"
    export PATH="$PICO_TOOLCHAIN_PATH/bin:$PATH"
    cmake -S rp2040 -B rp2040/build -DCMAKE_BUILD_TYPE=Debug \
      -DPICO_SDK_PATH="$PICO_SDK_PATH" \
      -DPICO_TOOLCHAIN_PATH="$PICO_TOOLCHAIN_PATH"
    cmake --build rp2040/build --parallel 4
    arm-none-eabi-size rp2040/build/rp2040_bringup.elf
    arm-none-eabi-readelf -h -lW rp2040/build/rp2040_bringup.elf
    sha256sum rp2040/build/rp2040_bringup.elf scripts/program-rp2040.sh

Require correct SDK/toolchain, all LOAD virtual and physical ranges (including BSS and stack reservations) in 0x20000000–0x20041FFF, no flash load address, valid Thumb entry and verified image. Preserve no_flash target; ensure ROM source generated as a single const array (linked to SRAM, not XIP), memory budget and stack headroom, no duplicate arrays or host-only libs. Check generated image ID matches host tests. Baseline heartbeat independent of SPI and UART still works. Run script syntax checks and existing loader/remote-build mock tests where relevant.

FPGA bitstream: use known matching apple-iie-fpga baseline and exact build artifacts; verify Quartus source hashes, fitted pin map, clock profile, timing/constraints and SDRAM timing sign-off for selected board. Don't confuse successful fit with STA closure. If required to rebuild, use `bash scripts/build-cyclonev.sh apple_iie 5CEFA5F23I7` on devel and review results with owner. Tray loads only with existing `program-cyclonev.sh --sram <exact remote artifact directory>`. See [Cyclone V workflow](../cyclone-v-workflow.md). Do not flash either device's configuration memory, even after first successful boot.

## Gates E/F — Physical board sequence

Before connecting, confirm orientation, common ground, 3.3 V signaling, no 5 V on logic, confirmed Hobbytronics UART, loaded power and no backfeed. Power off while changing wiring. FPGA JTAG and RP2040 SWD use separate FT232H adapters on the new rig; existing old single-adapter workflow says disconnect the alternate harness. Use only one programming operation at a time until both adapters are uniquely enumerated/selected by serial or safe physical separation. Do not guess which FT232H is active; if tools cannot distinguish, disconnect the unused adapter on the host (safe target signals, power off before changing target wiring). Keep known-good flash backups untouched.

1. Load matching FPGA into SRAM using Tray. Leave RP2040 in known idle/safe state; observe VGA `1ST BOOT - WAIT`. If absent, resolve FPGA bring-up (clock/PLL, SDRAM, video, CPU) first. No firmware transport can fix missing bootstrap execution.
2. Check RP2040 SRAM load/heartbeat using previously qualified workflow; physically confirm timer works. Ensure new firmware starts from idle, verify CS/SCK/MOSI initial state. Validate Hobbytronics ASCII in isolation if possible (UART scope/capture, key character and polarity check). Keep keyboard silent for boot.
3. Copy exact ELF and loader from devel to Tray using owner-confirmed DEVEL_REPO path via SCP; compare SHA-256 to build outputs. Use `bash program-rp2040.sh --sram rp2040_bringup.elf`. Never use OpenOCD flash program/erase commands. Start a fresh coordinated reset/boot if prior attempt was active; reload RP2040 while FPGA reset or known waiting with fresh command, keep bus idle through reset, ensure pads initialized again.
4. Initial transport evidence: logic analyzer or scope capture CS-high five pulses, CS-low thirteen payload plus one trailing, nominal maximum 250 kHz and measured min setup/hold, MISO flags and first opcode/ACK. Full boot service may take tens of seconds; observe progress counters rather than repeatedly resetting. If errors, compare exact expected waveform; try known slower diagnostic rate only after coordinated reset. Record state, last flags/selector, byte index and timeout.
5. Observe full download completion on RP2040 and VGA transition to actual Apple ROM/BASIC prompt. Photograph/capture display; verify no disk boot attempted and no slot 7 service. A hung screen after bytes sent is not success; inspect CPU ROM handoff via simulation and correlate fresh transfer evidence.
6. Owner plugs keyboard to Hobbytronics host, types the five commands in [04](04-keyboard-paddles.md) — arithmetic plus four PDL readings — manually on VGA. No scripted input substituted for owner's test. Record result of each line and repeatability; compare simulation reference. If prompt works but typing does not, isolate UART bytes then keyboard selector/pending flag and real Apple strobe. If paddles differ, check exact raw register writes, trigger timing and PREAD loop reference, not an ad hoc offset. Preserve logs.
7. Repeat one clean coordinated reset and download without power-cycle programming flash. Verify same result. Volatile SRAM programming means power loss discards loaded images; persistent configuration is future approved work. If performing read-only flash preservation checks, follow existing workflow without overwriting originals; no automatic restoration.

## Acceptance record (fill in as work progresses)

| Evidence | Result |
| --- | --- |
| Firmware and FPGA source revisions, bitstream hash/clock/STA profile | pending |
| Input ROM/hash, generated payload/hash, slot profile and ELF checksum | pending |
| Host generator/firmware tests and reference parity | pending |
| Real RTL wire + BASIC no-slot tests at 50.35 and 100.7 MHz | pending |
| GPIO SPI min timing/CS framing and actual Hobbytronics UART settings/pins | pending |
| Physical bootstrap prompt and observed 0x10/0x60 | pending |
| Transfer consumed count (57367), elapsed download time, no faults | pending |
| VGA actual Applesoft prompt, arithmetic result | pending |
| Raw paddles 128 / 128 / 200 / 100; simulated BASIC PDL reference | pending |
| Owner measured PDL(0), PDL(1), PDL(2), PDL(3) and repeat | pending |
| Coordinated reset rerun and flash preservation status | pending |

Stop when the owner has typed the paddle commands and agrees the observed results establish the hardware baseline. Future XA slots, hard drive, SD, mouse/RTC, native USB host, DMA and SPI-rate optimization are follow-on work, not prerequisites.
