# Apple FPGA integrated verification — Phases 6C–6D

See [the approved integration plan](../INTEGRATION_VERIFICATION.md).
This first gate (6C-0) elaborates one production apple_fpga_core model
containing both accepted subsystems, with the real SDRAM and VGA pins.
The 6C-0 gate did not modify either standalone project or production RTL.

## Run

From rtl/apple_fpga/rtl_fpga:

```sh
unset VERILATOR_BIN
systemd-run --user --scope -p MemoryMax=2G -p TasksMax=64 \
    bash integration_verification/run_phase6c.sh
```

Default run: 60 apple_system cases per frequency, 33 current VGA cases
at 100.7 MHz/CAS 2, then all integrated cases per frequency (currently twenty).
Use --integration-only for the integrated cases once the
standalone baselines are recorded. Each profile has its own build tree.
One build job; no SDL or external CPU RTL.

## Phase 6C-0 wiring/reset smoke

The wrapper connects every system/memory port directly; it does not
generate phase enables, remap the memory address or synthesize responses.
CMake copies the canonical SDRAM/VGA pin model sources into its build
directory and compiles them against a minimal Vapple_fpga_core adapter.
The deterministic scheduler processes external SDRAM pins before the
master edge, then evaluates the same generated model. The existing VGA
capture is advanced at the same settled pixel-enable point; an independent
observer checks full raster counts. RAM's initial A0 fill is the existing
functional model initialization, not an Apple ROM or screen fixture.

The CPU stimulus holds a neutral C0F0 read across initialisation and
normal physical bus slots. It checks real ready handoff, 96/48-edge
cadence, high/low widths, exact local completion on qualified rises,
no completion in the partial startup phase, no halt/IO side effects,
no unsolicited SDRAM writes, physical refresh gaps/CAS, real SDRAM
read activity and one full VGA raster without sticky errors.

This is deliberately not the full 6C-1 transaction harness. CPU
read/write requests, PROM accesses, SPI scheduling, logical/physical
memory scoreboards and pixel comparisons follow the staged plan;
no temporary C++ translation or memory response model is introduced.
Actual CPU RTL and physical board timing remain outside this gate.

## Phase 6C-0 acceptance

Owner confirmed all 154 executions passed on devel on 2026-12-14:
60/60 system tests at both clocks, 32/32 video tests at the default
100.7 MHz/CAS 2/tREFI 7812 ns profile and 1/1 integration smoke at
both clocks with CAS 2/tREFI 7812 ns. Tested commit: `78430525c476f0a955c06935ab1a63a286febd76`.
No corrections were reported. This accepts the wiring/reset scope,
not full memory/DMA/video functional integration. Next: 6C-1.

## Phase 6C-1 — real CPU transaction timing

Three additional cases use the existing accepted MMU/IOU reference sources
and the actual generated CPU phase/ready/response pins. The driver stages
requests in low phase, waits for the real rise, holds through the real
fall and demands exactly one completion strictly before falling capture.
It checks read validity and retention, local and PROM completion offsets,
and IO side effects only at fall. The physical SDRAM observer independently
reconstructs addresses from ACTIVE/READ/WRITE commands and DQM lanes;
logical expectations never drive the DUT or the canonical pin model.

| Case | Scope |
| --- | --- |
| startup_prom | All 288 PROM bytes, FEDF outside the overlay, FEE0 reset target, C046 read/write handoff to cold/hot real backing ROM |
| local_io | Speaker/cassette/annunciators, MMU/IOU status, C019 at real rise, complete raster during local accesses |
| memory_bus | Cold/hot cache fills, MAIN/AUX0 lanes and neighbours, physical writes, CPU data/instruction coherence and index conflict |

The original wiring_reset case is retained. Phase 6C-1 accepted by
the owner on 2026-12-15 following the source-line snapshot correction
in c53d27b; all tests passed. The exact execution transcript was not
provided in chat. See the integration plan for the correction.

## Phase 6C-2 — CPU and real SPI DMA

Five new cases, labelled phase6c2, use the existing master-edge scheduler,
independent MMU/IOU/byte scoreboard and physical SDRAM observer. The
canonical SPI controller source is compiled unchanged against an adapter
that executes real CPU cycles or advances the same clock while halted.
There is no second memory model or host-supplied completion.

| Case | Scope |
| --- | --- |
| cpu_banks | MAIN/all AUX, independent RAMRD/RAMWR, ALTZP, 80STORE, LC/slot mapping, post-boot AUX15 alias |
| dma_mapped | Real SPI halt/grant, mapped local/PROM/memory, all AUX, LC/slot, resume |
| dma_direct | All 17 banks, physical lanes, bank-crossing INC, invalid addresses and boot protection |
| dma_coherence | CPU-to-DMA reads, mapped/direct DMA writes, warmed data and instruction cache invalidation and conflicts |
| dma_peripherals | Halted mailbox/keyboard/joystick/paddle, direct-mode publication, complete VGA raster while stopped |

Run --integration-only for nine cases per clock (18 executions), or
without arguments for 171 executions including standalone baselines.
To isolate this gate after building a profile:
`ctest --test-dir integration_verification/build-100700000-cl2-refi7812 -L phase6c2 --output-on-failure`.
Owner accepted 6C-2 on 2026-12-15: 18/18 integrated cases and 171/171
full default regression at 05133b1. No production RTL changes.

## Phase 6C-3 — VGA pixels through real Apple interfaces

The standalone video_reference.cpp and the canonical external VGA capture
are compiled unchanged. All screen data is written through real CPU,
mapped DMA or direct DMA. All video switches are set through C0xx
transactions, never through direct DUT control pins. Every compared
complete frame checks 307,200 VGA pixels (four capture samples each),
including borders, and retains all prior bus/refresh/sticky-error checks.

| Case | Scope |
| --- | --- |
| video_text | 40/80 columns, both pages, all glyph classes, ALTCHAR, 80STORE page masking |
| video_graphics | LORES/DLORES, HGR/DHGR, both pages, MIXED40/80, AN3 width inhibit, TEXT overrides HIRES without clearing its latch |
| video_live | Exact mid-fetch mode/page splits, active text/HGR writes, CPU read/write scroll |
| video_dma | Mapped DMA MAIN + direct DMA AUX0 screen writes, mapped mode switch and legacy SPI traffic while halted, CPU resume |
| video_aux_isolation | CPU and direct DMA writes to AUX1–15 do not affect MAIN/AUX0 video |

Use -L phase6c3 to select the five new cases; --integration-only now runs
14 cases per clock (28 total). Full default runner: 181 executions.
Compilation and execution pending on devel. No production RTL change.
Long stress, reset recovery, full bootstrap and hardware CPU remain
subsequent gates.

## Phase 6C-3 acceptance

Owner confirmed the five directed cases and both 14/14 integration
profiles passed at 0565bb1 on 2026-12-15. Standalone regression was not
rerun at this gate by agreement; include it in the 6C-4 acceptance.

## Phase 6C-4 — sustained traffic and recovery

| Case | Scope |
| --- | --- |
| stress_mixed | Fixed seed 65c02a11, 40,000 CPU + 5,000 mapped + 5,000 direct data requests, all 17 banks, cache hits/conflicts, concurrent SPI and complete pixel checks, controlled screen updates |
| reset_cpu | Idle, staged CPU write, in-flight cache miss, before/after actual SDRAM WRITE, retained memory/video and cold caches |
| reset_dma | Wire-timed queued/armed/active command interruption, before/after sampled SDRAM WRITE, partial SPI frame replay protection, fresh ownership/PROM |

Run the new cases with -L phase6c4. The normal default runner now has
187 executions (120 system + 33 VGA + 17+17 integrated).
The separate matrix runner qualifies both clocks and CAS 2/3 at normal
7812 ns and aggressive 1953 ns, with one build job and distinct profile
directories:

```sh
systemd-run --user --scope -p MemoryMax=2G -p TasksMax=64 \
    bash integration_verification/run_phase6c_matrix.sh
```

The matrix runs all 33 standalone VGA and 17 integrated cases for each
of eight profiles (400 executions); the 120 system cases run once per
clock via the default runner, not repeated for CAS/refresh variants.
Use --stress-only for just the three 6C-4 cases per integrated profile.
3906 ns remains optional. Compile and run on devel before acceptance.

### Reset startup observer correction

At 88e40c36, the default integration run passed 15/17 cases including
stress_mixed; both reset cases failed the same startup replay assertion.
Pre-ready video reads must be classified independently of the raw CPU
clock, because the bridge enables CPU slots only at ready handoff.
The corrected observer separately checks the first physical video word,
rejects pre-ready writes, and retains the zero CPU reads/writes during
reset startup requirement. No production RTL changed. Re-test pending.

## Phase 6C-4 accepted

Owner confirmed all remaining regression and matrix tests green at
7ac4c82 after the early CPU read response correction. Default runner:
187 configured executions; extended matrix: 400 configured executions
across eight profiles, including overlapping default-profile cases.
Standalone SDRAM core/MMU: 11/11 and 6/6, with 2,743 early reads and
zero stretched phases. Legacy C++ model skipped (sources absent).
See [the acceptance record](../INTEGRATION_VERIFICATION.md#phase-6c-4-acceptance)
for scope and evidence. Next gate: 6C-5 actual bootstrap.

## Phase 6C-5 — production bootstrap through SDRAM

Three cases: boot_download, boot_truncated, boot_reset_retry. Reuse
production software CPU, embedded XA and ROM backing/stream sources,
the accepted pin-level SPI transport, integrated bus harness and
physical SDRAM/VGA models. Verify every physical image write and
read back the full image + reserved slot-3 region through real DMA.
No memory preload or PC shortcut; stop at first downloaded opcode.
See the integration plan for the complete acceptance scope.

```sh
B=integration_verification/build-100700000-cl2-refi7812
cmake --build "$B" --parallel 1
ctest --test-dir "$B" -L phase6c5 --output-on-failure -j1
```

Default regression: 193 executions. Extended matrix: 424 executions.
Both scripts automatically include the three new cases. Long boot
tests have a 3600 s watchdog. Results pending on devel.

## Phase 6D — hardware P65C816

The new production top `../apple_fpga_cpu_top.v` instantiates the same
subsystem and the existing P65C816 through `apple_fpga_cpu_adapter.v`.
The hardware CPU owns every CPU request and the DMA halt acknowledgement.
The harness uses only physical SPI, SDRAM and VGA pins and passive CPU
observations, with the same independent MMU/IOU, pin and ROM checks.
No software CPU execution, raw memory preloading or PC forcing.

The accepted hardware CPU target remains opt-in; build it explicitly from rtl_fpga:

```sh
B=integration_verification/build-hardware-100700000-cl2-refi7812
cmake -S integration_verification -B "$B" \
  -DCMAKE_BUILD_TYPE=Release -DINTEGRATION_HARDWARE_CPU=ON \
  -DINTEGRATION_CLOCK_HZ=100700000 -DINTEGRATION_CAS_LATENCY=2 \
  -DINTEGRATION_REFI_NS=7812
cmake --build "$B" --target hardware_cpu_tests --parallel 1
ctest --test-dir "$B" -R '^hardware_cpu.cpu_reset$' --output-on-failure -V
ctest --test-dir "$B" -R '^hardware_cpu.cpu_dma$' --output-on-failure -V
ctest --test-dir "$B" -R '^hardware_cpu.cpu_boot$' --output-on-failure -V
```

Stop at the first failure. Preserve the exact clock/CAS/tREFI profile
and the CPU diagnostic line. After the directed tests pass, build and
run the existing external-CPU target with its normal scripts, then
repeat hardware tests at both clocks/CAS/refresh profiles. The first
hardware gate ends at the first downloaded ROM opcode; it does not
certify arbitrary program execution or real-board timing. IRQ/NMI/ABORT
are held inactive and WAI/STP/native-bank execution are not qualified.

### Complete Phase 6D regression

After the initial directed hardware cases are green, run from rtl_fpga:

```sh
bash integration_verification/run_phase6d.sh
```

The new runner first builds/runs the three autonomous CPU cases at
both master clocks (100.7 and 50.35 MHz), CAS 2 and 3, and refresh
intervals 7812, 3906 and 1953 ns: 12 profiles / 36 CTest executions.
It uses separate build-hardware-* directories and one build/test job.
Then it runs the standalone boot-map (including invalid CPU cycles)
and SDRAM timing checks, the 193-execution default Phase 6C regression
and the 424-execution extended Phase 6C matrix. The total configured
CTest count is 653; these are executions, not unique test cases, and
exclude the additional standalone script checks. The existing default
and extended Phase 6C suites overlap by design. The runner exits
nonzero on a failing build or test group, and stops immediately within
each hardware profile on the first failing test.

Use `bash integration_verification/run_phase6d.sh --hardware-only`
to repeat just the 36 hardware-CPU executions. This is integration
qualification, not full 65C816 ISA or physical board sign-off.

### Direct SD boot regressions

The same `INTEGRATION_HARDWARE_CPU=ON` build assembles the FPGA SD ROM and
diagnostic sector with native XA. Run `ctest --test-dir "$B" -L sdcard --output-on-failure`
to select the new tests without repeating the legacy
matrix. No SD device or special host permissions are required.

| Case | Coverage |
| --- | --- |
| `hardware_cpu.sd_boot_sdhc` | Reset, normal firmware download and Apple slot scan, synthetic boot block, both ProDOS units, read/write with an unaligned RAM buffer, padding and invalid-MBR rejection, physical LBA/CRC checks |
| `hardware_cpu.sd_boot_sdsc` | Same drive and layout checks, using byte addressing and CMD16 |
| `hardware_cpu.sd_prodos_image` | Boots the repository's ProDOS image to its startup selector through the SD wires and checks that ProDOS installs both drive vectors |

All three keep the production CPU, MMU, SDRAM and boot overlay. The two SPI
links are independent; the SD model uses CS/SCK/MOSI/MISO only. These tests
do not qualify physical SD timing or the socket. For the card layout and
bring-up steps, see [the Fedora guide](../sdcard/sdcard-fedora.md).

The unmodified ProDOS image exposed an emulation-mode `RTI` bug: its last
cycle pulled the high PC byte and also advanced the stack as if a native-mode
program-bank byte followed. The CPU now omits that final increment in
emulation mode. The diagnostic sector checks the resulting stack pointer
before testing the disk ABI.

### Phase 6D acceptance

Complete owner-supplied `phase6d-regression.log` at afde86c was
reviewed: 653/653 CTest executions passed (36 hardware, 193 default,
424 extended), both standalone boot-map clocks and all standalone
SDRAM timing/core/MMU checks passed, one legacy C++ model check
skipped because its sources are absent. The full runner reached its
final PASS marker. See the [acceptance record](../INTEGRATION_VERIFICATION.md)
for the exact evidence and remaining board-level qualification.
