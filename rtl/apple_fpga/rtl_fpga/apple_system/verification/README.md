# Apple system independent verification

Phase 1: MMU, language card, ROM mapping and CPU transaction interface.

Initial accepted baseline: owner confirmed zero-warning lint and
boot_map_tb PASS at 100.7 and 50.35 MHz, plus byte-exact embedded XA
generation. This suite adds coverage; no production RTL changes.

## Build and run

Use one build job and one test process at a time. Never export
VERILATOR_BIN to the Perl wrapper. The CMake configuration also unsets it.
From this directory:

```sh
unset VERILATOR_BIN
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 1
ctest --test-dir build --output-on-failure -j1
cmake -S . -B build-50 -DCMAKE_BUILD_TYPE=Release -DSYSTEM_CLOCK_HZ=50350000
cmake --build build-50 --parallel 1
ctest --test-dir build-50 --output-on-failure -j1
```

For the Fedora VM, the provided run_phase1.sh uses a resource-bounded
systemd scope in the documented invocation in the parent README.
Each case has a 300-second CTest timeout; each process starts from reset.
To inspect a passing test's transaction counts use ctest -V -R NAME.

## Architecture and independence

Production apple_system plus its normal dependencies and PROM are
Verilated; no alternate RTL, hierarchy pokes or forced internal registers.
CPU transactions are issued on public ports. The backing memory contains
1,114,112 logical bytes and only sees the captured translated address,
direction, write data and select from the DUT. This model does not perform
Apple translation, SDRAM shuffling, caching or video processing.
A separate stateful range-based MMU reference predicts expected mapping
from CPU transactions alone. The reference's expected byte array is never
used to drive DUT memory. Compare actual ownership/address and returned
data on every cycle; compare the entire memory arrays at checkpoints.
The boot image is read independently from boot_rom.hex for expected bytes.
Unscored local I/O data still has its bus ownership and completion checked.

## Phase 1 coverage (14 cases)

| Test | Coverage |
| --- | --- |
| ram_0 .. ram_7 | All 64 combinations of RAMRD/RAMWR/ALTZP/80STORE/PAGE2/HIRES; every address 0000-BFFF, read/write/read, alternating M1; 9,437,184 RAM transactions total before setup/status |
| address_space | Four full 64K ascending read and descending write sweeps, stateful C0xx/Cx side effects, boot and normal operation |
| aux_banks | All 256 C073 data values in both boot states; high nibble ignored, reads do not select bank; boundary and independent sentinels |
| language_card | 32x32 ordered pairs of all mirrored switch addresses/directions, prewrite/read/write state, status, both D banks and full D000-FFFF address sweeps in MAIN/AUX |
| slot_rom | All INTCXROM/SLOTC3ROM combinations, full Cn00-CnFF and C800-CFFF windows for all 7 slots, write qualification and read/write release at CFFF |
| boot_protection | All 288 PROM bytes and the lower boundary, boot write paths, C046 read/write distinction, selector left at 15, all post-boot normal/LC/slot writes, byte-exact ROM snapshot, reset reopens loading |
| bus_timing | Real 96/48 master cycles per CPU period, every legal memory response edge in high phase, premature invalid response, local/boot ownership, retention, reset of pending transaction and initial partial phase |

Large sweeps use four master edges per CPU half-phase to accelerate
functional checks; this is not a timing qualification of peripherals.
bus_timing uses the actual clock ratio, checks pulse/data timing on each
master edge, and assumes the documented CPU bus stability contract.
Phase 1 intentionally preserves the inherited CPLD LC and slot semantics
(including read/write switch accesses and C073=15 alias after boot). It is
not a claim of independent exhaustive real-hardware Apple IIe compatibility.

The actual SPI wire protocol, IOMEM payloads, full IOU data/side effects,
paddle timing, floating bus, full CPU firmware execution, physical SDRAM,
and integrated CPU clock/startup behavior are outside Phase 1. Future
phases extend this same driver; no workaround logic in the memory model.

Status: owner confirmed 14/14 PASS at both 100.7 and 50.35 MHz on 2026-12-13.
The Phase 1 baseline is accepted.

## Phase 2: IOU and soft switches (7 additional cases, 21 total)

All tests exercise production apple_system through its public CPU bus.
The separate IOU reference adds independent expected video pins, annunciators,
speaker/cassette toggles and static readbacks. Phase 1 continues to score the
MMU and language-card state; no oracle value drives the memory or RTL.
All 14 output pins are compared before commit, at falling enable and during
the following low phase, for every Phase 2 transaction.

| Test | Coverage |
| --- | --- |
| iou_decode | All 256 C0xx addresses, read/write, four contrasting initial latch patterns, reset before each candidate (2048 cases); status and MMU probes after each |
| c00_matrix | All 256 states of C000-C00F write-only latches; every read mirror and every write command from every state; restore addressed latch and check all status |
| c05_matrix | All 256 states of C050-C05F latches; all 16 commands in both directions from each state; all annunciator outputs |
| video_controls | All 256 combinations of 80STORE, TEXT, MIXED, PAGE2, HIRES, ALTCHAR, 80COL, AN3; four RAMRD/RAMWR combinations with boundary addresses; raw vs effective PAGE2 |
| status_vblank | C010-C01F, C07F, C060/C068, both VBLBAR/cassette levels; mid-read VBL change cannot corrupt captured byte; real clock ratio |
| io_alias_reset | Same low-byte switch addresses in every non-C0 CPU page, both directions; held bus without enables, orphan fall, reset during pending access, not-ready cycle; real clock ratio |
| io_random | 32768 deterministic mixed CPU requests (80% C0xx), changing external blank/cassette levels, periodic status/MMU probes, memory checkpoints and reset |

The idle SPI controller is held at CS high/SCLK low. Idle keyboard/buttons
and unclaimed local reads use the established zero-data convention, not
a physical floating-bus model. Mailbox status/payload, non-idle keyboard,
button data and dynamic paddle readbacks are deferred to phases 3/4.
Speaker and cassette here are tested for address decoding and toggle
semantics, not analog behavior. No VGA rendering or SDRAM timing is
in this isolated test. Compressed phases are used except where noted.

Run both clock profiles with all previous tests:

```sh
unset VERILATOR_BIN
systemd-run --user --scope -p MemoryMax=2G -p TasksMax=64 bash run_phase2.sh
```

For just the seven new tests, append `--phase2-only` to the script.
Both builds are incremental, single-job, and use the original build
directories. Expected full regression: 21/21 per clock. Owner confirmed 21/21 at both
clock profiles on 2026-12-13. Phase 2 accepted.

## Phase 3: SPI/IOMEM transport (7 additional cases, 28 total)

All new tests use the full 96/48 master clocks per CPU cycle, the production
SPI slave and IOMEM. A reusable controller schedules CS/SCLK/MOSI and samples
MISO before each SCLK rising edge while normal CPU cycles continue. Five
CS-high preamble clocks advertise KBD/RX/TX pending bits; five selector bits,
eight payload bits and the legacy trailing edge follow with CS low.
No RTL hierarchy, mailbox injection, forced pending flag or CPU-side
workaround. The scheduler only drives pins. CPU and controller expected
values are asserted independently. Phase 1 bus/memory assertions remain
active; Phase 2 idle-only keyboard/button read expectations are disabled
during active SPI, with explicit Phase 3 transport assertions instead.

| Test | Coverage |
| --- | --- |
| spi_tx_bytes | All 256 CPU-to-controller bytes at C0F1, occupied mailbox overwrite rejection, empty frame reply |
| spi_rx_bytes | All 256 controller-to-CPU bytes, occupied mailbox backpressure and read-only consume at C0F2 |
| spi_duplex | All eight status combinations, independent TX/RX/KBD ownership, basic keyboard handshake |
| spi_framing | Abort at every 0-12 payload edge count, 13th-edge commit, normal trailing edge, overlong frames, all 32 selector encodings |
| spi_publish_edges | Payload completion positioned -4..+4 edges around CPU fall for RX and TX ACK; exact pending visibility including synchronizer delay; late TX after status snapshot deferred |
| spi_reset_frames | Reset selected frame with SCLK frozen high/low, disarmed continuation, clean restart of all three mailboxes |
| spi_mixed | 4096 reproducible mixed CPU/controller operations with independent mailbox state, varying pin timing, memory traffic and resets |
| sd_iomem | Disjoint C0F1–F3 and C0F4–FC decodes, reserved reads, pending RX across SD buffer accesses, unchanged SD offsets across mailbox accesses, overlapping physical wire activity and divider floor |

Half-SCLK durations vary from 4 to 20 master clocks in the bulk/mixed
tests, with asymmetric deterministic jitter; this is digital synchronizer
and phase coverage, not metastability or physical timing qualification.
The late-status test uses a slower SCLK to make the race deterministic.
All selectors are exercised; actual paddle measurement and exhaustive
keyboard/button value verification remain Phase 4. No real controller
firmware or CPU core is executed yet. Owner confirmed 28/28 at both master
clocks on 2026-12-13. Phase 3 accepted.

From this directory:
```sh
unset VERILATOR_BIN
systemd-run --user --scope -p MemoryMax=2G -p TasksMax=64 bash run_phase3.sh
```
Optional `--phase3-only` selects the SPI/IOMEM tests including `sd_iomem`.
The SD addition makes the complete Phase 3 regression 29 tests per clock;
historical acceptance counts above describe the earlier baseline.

## Phase 4: onboard peripherals (10 additional cases, 38 total)

All new scenarios run the production apple_system at full CPU timing and
use the existing SPI pin scheduler. No paddle or keyboard state is
injected through hierarchy. Phase 1 bus/memory assertions stay active.

| Test | Coverage |
| --- | --- |
| keyboard_values | All 256 SPI bytes (low seven bits retained, D7 owned by RTL), all 16 keyboard mirrors and all C01x status/clear addresses, independent AKD press/release, busy rejection and reset |
| joystick_buttons | All 256 selector-8 bytes, all 8 button combinations, upper bits ignored, both mirrors, write isolation, cassette input, truncated frame and reset |
| peripheral_publish | Keyboard and button frame commit at -4..+4 master edges around CPU fall; visibility and captured byte retention |
| paddle_0 .. paddle_3 | 256 full measurements across four cases; every value 0..255 on each of four channels, both read mirrors, exact last-high/first-low CPU read on each channel |
| paddle_triggers | Defaults, C070 read/write, C073 write vs read, non-trigger C07x, simultaneous values, repeated triggers while busy, held strobe through release |
| paddle_snapshot | Update all four values over SPI during charge; old snapshot stays active, next trigger sees new values; truncated updates ignored |
| paddle_reset | Reset at several charge/release boundaries, ignore not-ready strobe, restore defaults and verify a new measurement |

Paddle timing contract: trigger accepted on a CPU rise while idle; output
asserts after that edge. A count advances every 13 CPU periods. Comparison
occurs at the CPU rise using the pre-edge count. At value N the comparator
clears on CPU rise 13*N+1 measured from the trigger. Since IOMEM captures
the pre-edge output, the last high read is at 13*N+1 and the first low
read at 13*N+2. Thus even zero has a measurable high interval. The last
possible low read begins at cycle 3317. The complete measurement stays
busy until the maximum-count comparison, even if all four channels have
already gone low. RELEASE requires an inactive strobe before accepting a
new trigger. This checks the existing digital CPLD-derived timing contract,
not calibrated analog Apple IIe RC characteristics.

Matrix values rotate by 64 to avoid simultaneous threshold reads across
channels and allow exact two-sample checks on every channel at every value.
Four additional directed scenarios cover simultaneous values, snapshots,
reset and triggers. Speaker/cassette output decode was checked in Phase 2;
this phase adds cassette input isolation during active controller traffic.
Physical SPI metastability and Quartus timing closure remain outside the
simulation. Owner confirmed 38/38 at both master clocks on 2026-12-13.
Phase 4 accepted (phase4 6.97s at 100.7 MHz, 3.55s at 50.35 MHz).

From this directory:
```sh
unset VERILATOR_BIN
systemd-run --user --scope -p MemoryMax=2G -p TasksMax=64 bash run_phase4.sh
```
Optional `--phase4-only` selects only the ten new tests. Full regression:
38/38 at each clock.

## Phase 5: production bootstrap execution (6 additional cases, 44 total)

Reuse the repository's cycle-stepped 65816 CPU model in emulation mode,
production rom_backing.c and rom_download_stream.c, and slot 7 firmware
assembled with the same embedded XA. CMake builds the host assembler and
generates the slot image. No legacy CPLD emulator, GUI or SDRAM model is
linked. The actual FPGA PROM code runs from reset; no preloaded ROM or
scripted CPU bootstrap operations. CPU bus requests go through Driver;
internal software-core cycles use a benign RAM read to keep clock cadence.
The SPI controller independently polls real MISO status, accepts opcode
10, and sends the production envelope and records through selector 1,
respecting mailbox backpressure. It cannot see CPU PC or reference state.
Only actual translated bus writes populate the poison-initialized memory.

| Test | Coverage |
| --- | --- |
| boot_download | Delayed response, actual 57,367-byte stream, all 57,344 image writes exactly once, six-byte MAIN handoff, C046 release, reset vector and first downloaded opcode, register state, ROM protection |
| boot_bad_envelope | Individually corrupt ACK, success status, both length bytes; fail closed |
| boot_bad_headers | Corrupt first record's three header fields and a later record after a valid first record |
| boot_bad_end | Entire valid data image followed by invalid END; overlay retained |
| boot_truncated | Prefix ending during record data; CPU waits without release or extra writes |
| boot_reset_retry | Interrupt a real download, reset CPU/RTL without clearing backing memory, then perform complete download and protection checks |

The six approved ROM ranges are independently checked by byte and write
count. Scratch below 1000 is allowed, slot 3 remains poisoned, MAIN
startup text and handoff bytes are verified. The final acceptance
boundary is the first fetched downloaded Apple ROM opcode; this does
not claim ProDOS startup, CPU RTL equivalence, actual controller firmware
execution, SDRAM integration, or hardware timing closure. The CPU model
and the transport service are independent test components, not production
RTL substitutes. All cases use real 96/48 CPU clock ratios, 8-million CPU
cycle safety budget per boot and CTest timeouts. Owner confirmed 44/44 at
both master clocks on 2026-12-13. Phase 5 accepted.

```sh
unset VERILATOR_BIN
systemd-run --user --scope -p MemoryMax=2G -p TasksMax=64 bash run_phase5.sh
```
Optional `--phase5-only` selects only six new cases. Full regression: 44/44 at each clock, confirmed by owner.

## Standalone acceptance baseline — 2026-12-13

Tested commit: `dcf1f92e5190a6ac9b738eaefffb27c6bbf73b10`.

| Phase | Cases | 100.7 MHz | 50.35 MHz |
| --- | ---: | --- | --- |
| 1 MMU / bus | 14 | PASS | PASS |
| 2 IOU | 7 | PASS | PASS |
| 3 SPI / IOMEM | 7 | PASS | PASS |
| 4 peripherals | 10 | PASS | PASS |
| 5 bootstrap | 6 | PASS | PASS |
| Total | 44 | 44/44 | 44/44 |

88/88 executions reported by the owner on devel. All production apple_system
RTL remained unchanged throughout phases 1–5 after the initial accepted
lint/boot-map baseline. Two verification-only corrections were required:
hexadecimal literal tokenization (Phase 2) and incorrect interruption argument
in boot_reset_retry (Phase 5). The latter now requires 512 committed image
bytes before resetting, and verifies a complete retry.

This closes standalone apple_system verification, not full FPGA acceptance.
Next: integrate apple_system with apple_vga_memory using its real clock enables,
SDRAM/cache path and video controls, retaining the software CPU and SPI stimulus
initially to isolate integration defects. Then qualify the hardware CPU core,
complete firmware/OS startup and board timing. Retain both standalone suites
as regressions; no host-side compensation for RTL defects.


## Phase 6A: isolated staged-register DMA engine (8 additional cases, 52 total)

See [DMA.md](../DMA.md) for the approved RTL and register contract. The
new Verilator top is apple_system_dma; system_tests and its original
44 cases are unchanged. The test driver advances the physical bus
period continuously (96/48 master edges). It drives staged bytes and
control_wr directly and checks only public pins; no SPI selectors,
internal state or substituted production logic are used.

| Test | Coverage |
| --- | --- |
| ownership | CPU halt request/ack and physical-fall grant/release, idle ownership, target switches, invalid accesses |
| transfers | All 256 values each direction, all 17 logical banks, data-pin stability, earliest and last valid response, 546 transactions |
| increment | First access requires staged address, bank carry, read/write continuation, boundary rejection, preserved sequence after rejection, invalidation on mode change/resume/reset |
| interlocks | Readiness wait, busy rejection, staged input mutation, invalid read-valid, stale response, sticky error and clear, atomic capture |
| protection | Post-boot AUX15 writes, increment crossing into ROM, pre-arm protection recheck, full aperture and CPU address limits |
| recovery | Missing completion and stale response, fatal hold, reset in queued/armed/active/completed states, loss of CPU halt ack |
| strobes | Identical consecutive control commands, persistent READ/WRITE without strobe, non-destructive result/status, completion retention |
| phase_alignment | Every master-clock offset in both target modes, every valid response position, exact rise/fall and first eligible arm |

From apple_system:
```sh
unset VERILATOR_BIN
systemd-run --user --scope -p MemoryMax=2G -p TasksMax=64 \
    bash verification/run_phase6a.sh
```
Use --phase6a-only for only eight DMA cases. Owner confirmed 52/52 at
both clocks on 2026-12-13 (104/104 executions). Phase 6A accepted.
Tested commit: `98f33cb53dcbf1c78d8e133dfcf6cc26f871381f`. The isolated response stimulus does
not qualify the actual SPI, system muxes, MMU, IOU, SDRAM or hardware CPU
halt logic. Phase 6B/6C cover those boundaries.


## Phase 6B: SPI-connected dual-mode DMA (8 additional cases, 60 total)

The approved Phase 6B RTL is unchanged. Tests use the existing wire-level
SPI scheduler and independent MMU, IOU and memory references. A halted
bus driver runs physical phase enables with CPU acknowledgement asserted,
never calling Driver::access during DMA. Real SDRAM-facing pins drive
the backing model; the expected mapping is assertion-only. CPU done and
read-valid must stay inactive while halted. The full backing memory is
compared at test end, including rejected/aborted transfers.

| Case | Coverage |
| --- | --- |
| dma_spi_ownership | CPU request/ack, grant, mode switching, resume, CPU/DMA shared memory |
| dma_spi_mapped | Boot PROM, IOU switches/status, AUX banks, language card, slot ROM |
| dma_spi_direct | Every backing bank, boundary bytes and raw soft-switch addresses, no Apple side effects |
| dma_spi_increment | Cross-bank stream, repeated control values, aperture rejection, mode invalidation |
| dma_spi_framing | Every abort length, staging/control atomicity, extended frames without replay, reserved selectors, non-destructive reads |
| dma_spi_peripherals | Mailboxes, keyboard, joystick and paddle timebase while halted in either mode |
| dma_spi_protection | Boot handoff, direct ROM protection, mapped post-boot alias and range rejection |
| dma_spi_recovery | Readiness wait, busy rejection, staged mutation, reset during queued access and frozen SPI frame |

Phase 3's all-selector test retains every selector and mailbox-integrity
check, but uses a harmless CONTROL write and expects the new read
selectors' reset values. Other accepted test logic is unchanged.

Run from apple_system:
```sh
unset VERILATOR_BIN
systemd-run --user --scope -p MemoryMax=2G -p TasksMax=64 \
    bash verification/run_phase6b.sh
```
Use --phase6b-only for the eight new cases. Owner confirmed 60/60 at
both clocks on 2026-12-13 (120/120 executions). Phase 6B accepted.
Tested commit: `a591698fa2a3d860d165cfdbe70bc703e165b497`.
The first run required a C++ syntax correction (27f6334, owner) and
an ownership-test correction (a591698): READ_DONE remains latched
across halt/resume, as specified. Both fixes were verification-only;
no changes to the approved Phase 6B RTL were required.
Actual bridge/cache and hardware CPU halt remain Phase 6C; the
standalone model does not qualify them.
