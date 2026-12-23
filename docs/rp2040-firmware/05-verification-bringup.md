# 05 — Verification and physical bring-up

This is a test-first implementation and operator checklist. Existing Phase 6D acceptance (653/653 configured CTest executions, including 36/36 autonomous hardware CPU tests and 12 successful full-ROM boots) provides the baseline, not evidence for this new firmware, empty-slot image, GPIO driver or physical board. Do not claim any new test passed until the corresponding evidence exists. Run tests on devel where practical; actual hardware work on Tray only. The implementation can be split across small commits but no tickets are necessary.

## Gate A — Host-only ROM utilities (before target build)

Implement Python unit tests and a small portable C/C++ or Python parity harness. Check CLI failure behavior, deterministic files, hashes, no-slot profile, strict input size, source byte parity, blank slots, slot-3 exclusion, LC split, exact payload length and headers, END and no stale output after regeneration fails. Use synthetic data for future supported slot gathering, including negative tests for slot 0/3, duplicates, invalid file/oversize. Compare against existing rom_backing/rom_download_stream code with all slot buffers initialized to zero; avoid rom_firmware_init() which assembles slot 7.

Run the host generator tests or regenerate the pinned artifacts:

    python3 -m unittest discover -s rp2040/tests -p 'test_*.py'
    python3 rp2040/tools/prepare_rom.py --apple-header \
        emulators/apple_iie/emulator/onboard/apple2rom.h \
        --profile basic-no-slots --out-dir rp2040/build/generated
    sha256sum rp2040/build/generated/*.bin

Record generated manifest and identity of the exact system image, not a dump copied from a different revision.

## Gate B — Native firmware unit tests

Build the independent CMake host tests (without Pico SDK). These compile the same production C modules, using mocked GPIO/time/UART operations for the unit cases:

    cmake -S rp2040/tests -B rp2040/build/host-tests -DCMAKE_BUILD_TYPE=Debug
    cmake --build rp2040/build/host-tests --parallel 4
    ctest --test-dir rp2040/build/host-tests --output-on-failure

Warnings clean; enable address/undefined-behavior sanitizers on native tests where supported. Tests should be deterministic, no actual wall-clock sleeps. A fake pin-response source is permissible for this unit-test layer only. Test cases:

| Area | Required assertions |
| --- | --- |
| SPI | Check the wire model and assembled PIO words: CS high idle, 5 CS-high rising edges, exactly 13 CS-low data rises and one trailing, MSB-first, MISO sampled one PIO tick before rising, high/low/setup/hold, idle on return, 5 status + 8 data |
| Poll | Selector 5 non-destructive, data FF not sentinel, zero reserved flag bits, all 8 meaningful flag combinations |
| IOMEM receive | No selector 0 unless advertised pending; 0x00/FF valid bytes, no consumption/handler invocation from absent pending |
| IOMEM send | Free-before-write, wait-for-clear, immediate clear accepted, no duplicate send after delayed consumption, payload exact including zero and FF, single SPI owner |
| Command | 0x10 receives 60, valid image envelope, status error with zero length; unknown receives 55, no HDD registration; only one response stream |
| Timeout/reset | Idle no timeout; independent fake-time advance, delayed byte boundary, mid-frame or partial boot fault, no auto replay, coordinated restart begins from first byte |
| ROM | Generated array/manifest CRC and sizes; cursor emits each byte once, final END once, no OOB access |
| Keyboard | ASCII/case, CR/LF, BS, ordinary punctuation, unsupported sequences, ring wrap/full/error count, no write while latch pending, no duplicate key, idle keyboard backpressure not IOMEM timeout |
| Paddles | Exact ordered selectors 3/4/6/7 -> 80/80/80/80 (E1–E4; original baseline 80/80/C8/64); selector 8 -> 00; no selector 9–16 transactions |

## Gate C — Real RTL and actual production firmware in simulation (before hardware)

Reference existing [Phase 6D documentation](../../rtl/apple_fpga/rtl_fpga/INTEGRATION_VERIFICATION.md) and `rtl/apple_fpga/rtl_fpga/integration_verification/`. Baseline CMake supports INTEGRATION_HARDWARE_CPU=ON, INTEGRATION_CLOCK_HZ, CAS latency, refresh. The existing hardware_cpu.cpu_boot case proves the existing reference service only and currently assembles slot7 as part of its fixture. Preserve it unchanged as regression. Add separate no-slot firmware integration case(s) linked against the **same portable RP2040 modules and generated payload** used in target build. New cases should be selectable independently; do not run the full matrix after each tiny firmware edit.

Suggested baseline command from repo root (existing CTest names, use appropriate VERILATOR_ROOT):

    cmake -S rtl/apple_fpga/rtl_fpga/integration_verification \
      -B rp2040/build/rtl-baseline-50350 \
      -DINTEGRATION_HARDWARE_CPU=ON -DINTEGRATION_CLOCK_HZ=50350000 \
      -DINTEGRATION_CAS_LATENCY=2 -DINTEGRATION_REFI_NS=7812
    cmake --build rp2040/build/rtl-baseline-50350 --parallel 4
    ctest --test-dir rp2040/build/rtl-baseline-50350 -R '^hardware_cpu\.' --output-on-failure

Repeat baseline cases at 100700000 in a separate build directory when needed. The firmware suite is independent of that build and runs both clock profiles by default, using the same integration top, hardware CPU, and SDRAM/VGA pin models. Use an optimized build for the real-clock full boot:

        cmake -S rp2040/tests -B rp2040/build/rtl-tests \
            -DCMAKE_BUILD_TYPE=Release -DRP2040_TEST_RTL=ON
        cmake --build rp2040/build/rtl-tests --parallel 4
        ctest --test-dir rp2040/build/rtl-tests -j 4 --output-on-failure

Use `-DRP2040_RTL_CLOCKS=50350000` to build only the physical board's default profile. Filter CTest with `-R firmware.spi_wire` for a short pin check, `-R firmware.boot_errors` for the malformed-wire cases, or `-R firmware.basic_keyboard_paddles` for a complete coordinated retry and BASIC test. Use `-V` to retain the measured simulated transfer time and paddle readings. In the host-test configuration, set `RP2040_TEST_SPI_PIO_HEADER` and `RP2040_TEST_KEYBOARD_PIO_HEADER` to the generated headers from a keyboard-enabled Pico build to check the assembled programs.

### Pin adapter implementation

Use the hardware CPU top (P65C816) with SDRAM model and VGA capture. The pin adapter models the nominal PIO timing, advancing FPGA master edges with a fractional accumulator and reading actual MISO. The compiled PIO waveform is checked separately. Feed UART bytes to the production keyboard service. Drive both 50.35 and 100.7 MHz, exercise relative phase offsets and diagnostic timing. Observe pins and actual CPU/MMU/SDRAM operations for assertions. Tests may inspect internal RTL for diagnostics but must not use it to implement firmware flow control. No simulated shortcuts: no direct writes to SDRAM, no PC/vector forcing, no overriding pending flags, no impossible immediate ACK, no injecting keys directly into Apple memory, no emulator software CPU in final gate.

Required test sequence:
1. Reset actual top. Observe bootstrap reset vector $FEE0, first instruction, disk-independent VGA waiting prompt and real command 0x10 (simulated CPU writes $C0F1). Confirm FPGA alone makes no progress absent service.
2. Run GPIO and command service at proposed bitrate using same payload as target. Score every byte consumed (including ACK, status/length, six headers, END total 57367) and all ROM physical writes to AUX15 exactly once in approved ranges (57344 total), correct data, slot-3 hole unchanged, all external slot regions transmitted zero where required, internal Apple ROM preserved. The existing reference test checks similar counts; compare actual firmware against it.
3. Verify restored mapping, handoff stub execution, one overlay release at $C046, correct read of downloaded reset vector $FA62 and first downloaded opcode; no firmware-issued DMA writes. Do **not** stop at reset vector: run actual original ROM through no-slot startup until interactive Applesoft prompt on actual VGA. If it stalls in monitor/slot scanning, isolate CPU/ROM/slot mapping with traces; no forcing PC or patching ROM.
4. Independently verify paddle writes before BOOT_DOWNLOAD ACK. Trace actual PDL strobe and D7 timing, all four channels and button defaults, both FPGA clock rates, reset defaults then configured values. Verify no readback assumption.
5. Provide UART fixture bytes for owner BASIC commands via production normalization/queue/mailer. Let actual ROM parse and echo, clear keyboard strobe and print to screen; observe VGA/text result (read captured pixels or actual text memory via test assertions, not generate fake text). Verify PRINT 2+3 = 5 and all four independent PRINT PDL(n) results; compare two repeated runs and record exact expected values per clock. Include real key ordering, CR and backspace.
6. Negative cases: no ROM image, wrong status/length/header, truncated stream, early END, missing consumption, key pending, SPI reset with CS asserted, independent FPGA reset midstream, coordinated restart. Bad envelope must not release overlay. Ensure firmware fault or bounded test watchdog, no automatic suffix replay or new command on partial stream. Confirm valid fresh coordinated attempt succeeds. Evidence must clearly distinguish simulated time from wall-clock runtime.

Use an optimized Verilator build and preserve the nominal 2 MHz physical-time model. The ~1.81 s simulated transfer does not include RP2040 FIFO software overhead, and neither the pin model nor the PIO waveform check measures board timing. Run the full boot at both FPGA clock profiles before claiming a regression pass.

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

1. Load the new FPGA image into SRAM. Verify the fitted `KEY1_RP2040_N` is R9 (RP2040 GPIO3). While GPIO3 holds reset low, VGA sync and `1ST BOOT - WAIT` may be absent; check them after reset release instead.
2. Validate Hobbytronics ASCII in isolation if possible (UART scope/capture, key character and polarity check). Keep the keyboard silent during boot.
3. Use the [compiled GPIO3-reset ELF](04-keyboard-paddles.md#load-the-matching-gpio3-reset-firmware), not the legacy GPIO18 firmware. Leave KEY1 **released** while loading, verifying and resuming the RP2040. Observe the heartbeat, GPIO3 low for at least 10 ms and then high, and SPI idle for the next 10 ms. Check VGA after release. If the LED blinks but there is no video, the optional [read-only boot probe](04-keyboard-paddles.md#diagnose-a-running-board-without-reloading-it) can inspect the live state. Do not power-cycle after the load or use any flash program/erase command.
4. Capture CS-high five pulses, CS-low thirteen payload clocks plus one trailing, nominal 2 MHz SCK with setup/hold, MISO flags and the first opcode/ACK. If there are errors, record stage, last flags/selector, byte index and timeout; repeat with a freshly loaded 250 kHz or 100 kHz diagnostic ELF if needed.
5. Observe full download completion on RP2040 and VGA transition to actual Apple ROM/BASIC prompt. Photograph/capture display; verify no disk boot attempted and no slot 7 service. A hung screen after bytes sent is not success; inspect CPU ROM handoff via simulation and correlate fresh transfer evidence.
6. Owner plugs keyboard to Hobbytronics host, types the five commands in [04](04-keyboard-paddles.md) — arithmetic plus four PDL readings — manually on VGA. No scripted input substituted for owner's test. Record result of each line and repeatability; compare simulation reference. If prompt works but typing does not, isolate UART bytes then keyboard selector/pending flag and real Apple strobe. If paddles differ, check exact raw register writes, trigger timing and PREAD loop reference, not an ad hoc offset. Preserve logs.
7. With Applesoft already running, reload only the RP2040 SRAM ELF and leave KEY1 released. Verify that a fresh bootstrap and download reach the same result. If KEY1 was pressed independently or the transfer failed, reload RP2040 to restart the service from byte zero. Volatile SRAM programming means power loss discards loaded images; no persistent programming.

## Acceptance record

Host/simulation evidence from devel, 2026-12-16. Owner-reported Tray results are identified separately below. Verilator 5.045 devel, CAS 2 and 7812 ns refresh were used for both FPGA clock profiles. Arm GNU 14.2.1 and Pico SDK 2.2.0 (commit `a1438dff1d38bd9c65dbd693f0e5db4b9ae91779`) were used for the two Debug SRAM ELFs.

| Evidence | Result |
| --- | --- |
| Source and fitted board evidence | Firmware tested from the implementation working tree over `6762666`; no RTL changes. Fitted bitstream hash, clock and STA pending. |
| Input ROM and boot profile | `basic-no-slots`; source ROM SHA-256 `c17bc38c75ba96c33a30c688a1efd60144811073423533fe7f8453cdd9457aab`; payload SHA-256 `ec7e4ec85990085880a69a395ba866b7a9d605697622edfd6254926bc00bf724`, CRC32 `a930c3b5`. |
| Host generator/firmware tests and reference parity | Passed: seven native CTest cases, including Python tests and full byte parity against the desktop producer. ASan/UBSan were not run on devel because the host GCC sanitizer runtimes were not installed. |
| Real RTL SPI, reset, invalid transfers and full BASIC tests | Passed at both 50.35 and 100.7 MHz (six cases, 13/13 with native cases). Unchanged `hardware_cpu` regression: 3/3 again at 50.35 MHz. |
| SRAM-only inspection | Both ELFs passed the loader's offline checks: Thumb entry `0x20000001`, all LOAD ranges in SRAM. Default image occupies `0x1361c` bytes in main SRAM including BSS/heap reservations; UART-enabled image `0x138a0`. Both reserve 2 KiB for the core-0 stack and link a single payload. |
| Original ELF and loader SHA-256 (before the GPIO18 follow-up) | UART off: `5244d9d954b7c5ef3f5105e8565086a02d62c9d0db0717218e50580f07ca6bde`; GPIO29 UART on: `84b063a7a4b951e4b084ec1a57a03221c32ceba7280c28a7477d93b1cd55f833`; loader: `a805dea06ba32b4b2c0e0e8c181a3cedbc2ca565430a05d0751643c5a87ebfa5`. The old ELF hashes do not identify the GPIO18 build below. |
| GPIO SPI min timing/CS framing and actual Hobbytronics UART settings/pins | Owner reported working 9600-baud Hobbytronics input on GPIO18. SPI waveform measurements pending. |
| Physical bootstrap prompt and observed 0x10/0x60 | Owner reported successful coordinated boot. Bootstrap prompt and wire-level 0x10/0x60 capture not recorded for this run. |
| Transfer consumed count, elapsed time and faults | In simulation at both clocks: 57,367 bytes and 57,344 AUX15 data writes in 9.867640 simulated seconds, no fault in the successful retry. Full test wall times were about 384 s and 750 s, respectively. Physical transfer timing pending. |
| Applesoft prompt, keyboard and arithmetic result | Owner confirmed boot, keyboard input and successful `PRINT 2+3` on Tray. The simulation also verified the arithmetic result `5`. |
| Raw paddles and simulated BASIC PDL reference | Raw 128 / 128 / 200 / 100; PDL(0..3) = **151 / 151 / 236 / 118** on both clock profiles, twice per channel. |
| Physical paddle commands | Owner confirmed `PDL(0)` through `PDL(3)` all worked on Tray. Exact readings and repeat results were not reported. |
| Coordinated reset and preservation | Full simulated restart passed on both clocks. Owner reported a successful coordinated SRAM load on Tray; repeat and flash preservation checks pending. |

### GPIO18 keyboard follow-up

The owner reported a physical boot and verified the Hobbytronics ASCII output at 9600 baud, but the prior ELF did not listen on GPIO18. The receive-only PIO build was checked with all 256 data bytes back-to-back, baud mismatch, a false start, and framing/break recovery in a cycle-level test of the assembled PIO program. Ten focused CTest cases passed, including that test, native firmware checks and both unchanged FPGA SPI clocks. To repeat the PIO test in CTest, point `RP2040_TEST_KEYBOARD_PIO_HEADER` at the generated header from the keyboard-enabled build.

The GPIO18 ELF SHA-256 on devel was `9d1d4ffb89412c9d47ced3af16bda33bee5ebaa660aeac4a42921b46e696b603`; the default UART-off ELF was `7db48ff431d87e9a9b59712544ca5ad6f4fcefb1b38dc3b59bae8cad13e3d8c3`. Both passed the loader's offline SRAM checks. Recompute the hash after rebuilding.

On 2026-12-17 the owner reported that the `tray-gpio18` bundle worked on Tray: load the FPGA first, hold FPGA KEY1 during the RP2040 SRAM load, then release KEY1 after the loader completes. Boot and keyboard input worked without running the standalone SWD probe. The owner confirmed the arithmetic and all four paddle commands worked on the board. SPI timing and exact physical paddle values were not recorded.

### Automatic reset and 2 MHz SPI follow-up

16/16 host CTest cases passed, including both assembled PIO programs and the 50.35/100.7 MHz FPGA regressions at modeled 2 MHz SCK. The full tests consumed 57,367 bytes and wrote 57,344 AUX15 bytes in about 1.81 simulated seconds per profile. Both reached Applesoft and verified the arithmetic, keyboard and paddle references above. The default 50.35 MHz Quartus fit reported GPIO3's FPGA net as an input on R9, 3.3-V LVTTL. Under the existing provisional constraints, worst setup/hold slack were +0.220/+0.104 ns.

On 2026-12-17 the owner reported a successful, fast boot on Tray after following the SRAM workflow, but the keyboard was silent. The workflow at that time built and copied the keyboard-disabled ELF by default; it now explicitly builds and loads the GPIO18-enabled ELF. The loaded ELF hash was not reported. A keyboard-enabled retry, warm reload, and physical timing capture remain to be checked.
