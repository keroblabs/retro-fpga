# Phases 6C–6D — Apple FPGA integration verification

Status: Phase 6D simulation accepted at afde86c: 653/653 CTest executions,
all applicable standalone checks passed; one legacy C++ model test skipped.
Next gate: board-specific Quartus synthesis, timing closure and physical bring-up.
Do not modify either accepted subsystem until an integration failure
has been isolated and a targeted correction reviewed.

## Starting point

- apple_system: 60/60 at 100.7 MHz and 50.35 MHz, tested a591698;
  Phase 6B acceptance f62fbb7. The DMA engine and SPI ABI are accepted.
- apple_vga_memory: 32 current standalone cases in verification/.
  Pre-single-instance Phase 4 clock/CAS/fast-refresh acceptance f7b66e1.
  Current single-instance baseline reconfirmed 32/32 at 100.7 MHz,
  CAS 2, tREFI 7812 ns as part of 6C-0 on 2026-12-14. Other current-map
  clock/CAS/refresh profiles remain for subsequent sign-off.
- Keep both existing standalone test projects and their regression commands.

## Proposed production boundary

Create a small synthesizable wrapper (working name apple_fpga_core.v)
with apple_system and apple_vga_memory instantiated exactly once.
No hardware CPU or RP2040 firmware in this stage. Expose CPU core bus
and halt request/ack, IOMEM SPI pins, cassette/annunciator/speaker,
SDRAM physical pins and VGA output. Export physical CPU clock, ready,
rise/fall enables and existing error/ready diagnostics for observability.

Connect memory's cpu_ready, cpu_rise_ce and cpu_fall_ce directly to
system; system's translated address, select, rw, m1 and wdata directly
to memory; actual rdata, valid and done back to system. Connect all
eight video controls system -> memory and v_blanking back to system.
One master clock and reset; one consistent CLOCK_HZ parameter; pass
CHAR_ROM_FILE, BOOT_ROM_FILE, CAS_LATENCY, T_REFI_NS and relevant SDRAM
configuration parameters unchanged. No clock mux, extra transaction
state, fake completion, address rewrite, display mode logic or host-side
patch in the wrapper. The real CPU wrapper is a separate later gate.

## Verification architecture

Proposed independent rtl_fpga/integration_verification/ CMake project
building the production wrapper as one Verilated model, no SDL.
Retain existing standalone projects. Reuse/adapt the following:
- apple_system/verification/source: independent MMU and IOU references,
  wire SPI scheduler, production bootstrap software CPU/ROM stream.
- verification/harness/rtl_interface: functional pin-level SDRAM model,
  VGA capture; verification/source/video_reference.cpp for pixels.
- Existing SDRAM model and SPI scheduler depend on their current model
  types/driver. Extract small pin adapters or make reusable components;
  do not duplicate Apple logic or link two generated models that pass
  signals through C++. No direct write/preload of SDRAM or framebuffer.
- One deterministic master-edge scheduler observes real ready/rise/fall;
  drives CPU request before the actual rise, consumes actual core response
  and finishes at real fall. Halt stimulus acknowledges only after
  retirement and releases after halt request drops. SPI advances on
  every master tick, independently of CPU execution.
- Real SDRAM commands/address/DQM/data determine model writes and reads.
  Reference MMU/IOU and logical byte scoreboard derive expectations from
  intended external accesses; independent physical mapping/checks detect
  double shuffle, bad lane or unexpected writes. Scoreboards never feed DUT.
  Compare pixels from external VGA pins against logical memory patterns
  and intended Apple soft-switch state. Allow only documented prefetch
  latency; discard partial frame when appropriate.
- Retain existing functional SDRAM model limitations: no analog/board
  electrical timing, leakage or physical retention qualification.

## Staged gates (review each before advancing)

### 6C-0 — baseline, elaboration and wiring review

Re-run 60 system cases per master clock and current 32 video cases at
default profile, confirm accepted source identity; extend profile
matrix at sign-off. Review wrapper ports and parameters, lint both
clock settings, build one generated model, no changes to subsystem RTL.
Review harness edge ordering and pin adapters independently.

### 6C-1 — reset, actual clock and bus smoke

Boot power-up and SDRAM init, ready stays false until real controller
ready; first partial phase has no Apple side effects. Verify real
96/48 master clocks per CPU period, high/low windows, no fabricated
CPU enables. Run idle, local C0xx, PROM FEE0/FFFC/FFFD and one cold
read/write/hot read via normal CPU pins. Assert exactly one completion
per issued CPU cycle, read validity through fall, no bridge dummy
completion overriding local/PROM response, no write in deselected slot.
Specifically inspect pre-edge rise enable versus registered cpu_clk
transition versus bridge capture; check startup ready handoff and the
completion pipeline from bridge to system before physical fall.
Check VGA raster counts and refresh command continuity. If needed,
capture bounded VCD/FST around first error, not full-run waveforms.

### 6C-2 — CPU and IOMEM/DMA memory/coherence

Start with directed short transactions:
- CPU writes and reads MAIN; all 16 AUX banks with actual C073 and
  RAMRD/RAMWR/ALTZP, 80STORE/PAGE2; language card and slot ROM.
- SPI CPU-mapped DMA repeats real IOU/MMU/IOMEM transactions; direct
  DMA uses logical address without side effects. Test bank boundaries,
  all four physical byte lanes, neighbour preservation, increments,
  out-of-range and post-boot ROM protection.
- CPU writes -> DMA reads, DMA writes -> CPU data reads and M1
  instruction fetches. Warm both caches before DMA writes; demonstrate
  invalidation, repeated hits and conflicting tags, no stale byte.
- Halt/ack/grant and resume using actual phase cadence, including idle
  DMA slots, both target modes, mapped local accesses and direct DMA.
  No phantom memory/I/O, duplicate completion, CPU response leakage,
  or missed refresh. Test all legacy SPI pending flags while halted.
- Track actual SDRAM commands, selected bus slots and completions,
  and check exact expected physical writes and logical readbacks.

### 6C-3 — video driven exclusively through Apple interfaces

Do not drive SW_* or preload display memory in the host. Set text,
80COL, ALTCHAR, PAGE2, 80STORE, HIRES, MIXED and AN3 by real CPU or
mapped DMA soft-switch transactions. Fill screens by CPU/mapped/direct
DMA, compare complete externally captured frames using existing oracle.
Cover 40/80-column text, LORES/DLORES, HGR/DHGR, mixed and page changes,
MAIN/AUX0 order, AUX1–15 isolation, C019 against actual blanking,
screen scroll and active scan writes. First prove static frames,
then vblank switches and midframe cases using documented prefetch
allowances. Halt CPU for multiple frames with active SPI/refresh;
verify raster counts, pixels and no underrun/fetch/phase-overrun.

### 6C-4 — sustained mixed traffic and recovery

Fixed seed scoreboard, short reproducible directed run then long
stress (target 50,000 bus transactions across all 17 logical banks).
Mix CPU accesses, mapped DMA and direct DMA with controlled ownership,
data/instruction cache hit/miss/conflict, video updates, SPI mailboxes
and physical refresh. Check max pin-observed refresh gap against
floor(CLOCK_HZ*T_REFI_NS/1e9), mode register CAS, no unsolicited writes,
stable screens for non-video traffic and exact settled frames.
Exercise reset while idle, queued/armed DMA, in-flight CPU/cache
transaction and SPI frame; retained physical RAM with reset controller
and invalidated cache. Account for actual committed writes rather
than assuming reset undoes them. Require recoverable real boot overlay
and fresh DMA session, no replay. Check both clocks, CAS 2/3,
normal 7812 ns tREFI, targeted stress at 1953 ns (3906 optional).
Keep profile builds separate and record exact results.

### 6C-5 — actual bootstrap through real SDRAM

Use the existing software CPU, execute actual 288-byte bootstrap
and real ROM-download stream over SPI, no ROM/RAM preload or CPU-PC
shortcuts in service. Verify real backing writes, expected 57,344
image bytes, C046 handoff, FFFC/FFFD and first downloaded ROM opcode.
Check screen prompt / output via VGA as applicable and post-boot
protection. Repeat truncated transfer and reset/retry; no premature
handoff. Use the existing Phase 5 stream producer and independent
image checks; do not invent a different protocol. This is the
integration acceptance endpoint, not ProDOS or hardware CPU proof.

## Acceptance and resource discipline

Each stage has individually selectable CTest cases and bounded
timeouts, deterministic seeds, failure diagnostics (master edge,
CPU address/operation, SPI selector/status, physical memory command,
frame/coordinate where applicable). Use one build job, existing
2 GiB / 64 task scope on devel initially, no full-run waveform dumps.
Separate short smoke tests from full frame/boot/stress cases; build once
per clock/profile, run selected labels for debugging and full suites
for sign-off. Test counts will be fixed after the test design review;
do not claim PASS for unexecuted cases. Preserve both existing suites.
Require no unexplained error, no orphan transactions, no unexpected
memory writes, no stale read, no missed refresh/overrun, all required
pixels and frame timing correct. Log actual profile and commit IDs.
If an integration failure occurs, reproduce minimally, determine
whether wrapper, harness or subsystem is wrong, and only then make a
reviewed change; rerun the affected standalone suite plus integration.

## Following gate — hardware CPU and physical target

Only after 6C is green, replace software CPU stimulus with production
CPU RTL and qualify genuine halt handshake at safe cycle boundaries,
instruction execution, interrupts/reset, firmware and OS boot.
Then Cyclone V build, STA/SDRAM timing, physical bring-up and RP2040
structured USB diagnostic scripts on Tray. No simulation result
substitutes for board timing or physical SDRAM qualification.

## Phase 6C-0 implementation checkpoint

Production wrapper: apple_fpga_core.v. Standalone pin-model sources are
compiled unchanged through a generated model-type adapter. The initial
wiring_reset test holds a neutral local read, checks real startup/clock,
SDRAM pin activity and refresh, and counts a complete raster. See
[integration_verification/README.md](integration_verification/README.md)
for the default baseline + integration command. SPI and full CPU bus
stimulus/reference adaptation remain subsequent gates. Neither accepted
production subsystem nor standalone verification project was modified.

## Phase 6C-0 acceptance — 2026-12-14

Owner reported the complete default runner passed on devel:

| Suite | Profile | Result |
| --- | --- | --- |
| apple_system | 100.7 MHz | 60/60 |
| apple_system | 50.35 MHz | 60/60 |
| apple_vga_memory | 100.7 MHz, CAS 2, tREFI 7812 ns | 32/32 |
| integration.wiring_reset | 100.7 MHz, CAS 2, tREFI 7812 ns | 1/1 |
| integration.wiring_reset | 50.35 MHz, CAS 2, tREFI 7812 ns | 1/1 |
| Total | | 154/154 |

Tested commit: `78430525c476f0a955c06935ab1a63a286febd76`. No RTL or harness corrections were
reported for this gate. Startup, neutral local transactions, real phase
cadence, refresh and complete raster timing are accepted at the smoke
scope. Full CPU memory transactions, DMA/cache coherence, pixel accuracy
through Apple soft switches, stress and bootstrap remain 6C-1 through
6C-5. Hardware CPU and physical board qualification remain separate.

## Phase 6C-1 implementation checkpoint

Three new real CPU bus cases (startup_prom, local_io, memory_bus) reuse
MMU/IOU references for assertions, independently observe physical writes
and CPU-slot cache fills, and qualify completion before the actual fall.
Existing wiring_reset remains. Four integrated cases per clock; run the
existing integration runner with --integration-only. Production RTL
unchanged; compilation and acceptance pending devel.

## 6C-1 first execution — open video-mode integration finding

Owner reported at 100.7 MHz/CAS 2/7812 ns: wiring_reset, startup_prom
and memory_bus passed; local_io failed at master edge 66928 with
CPU address 49235 ($C053). The runner stops on the first failing
profile; 50.35 MHz remains unexecuted in this report. Do not accept
6C-1 yet. Existing standalone VGA live_modes setup intentionally aligns
mode changes to blanking to avoid splitting fetch metadata mid-line.
The real CPU soft switches are asynchronous to line-fetch boundaries.
apple_vga_fetch marks fetch_error and invalidates a partially filled
line when width/color metadata differs from the first word. The recent
TEXT change at $C051 is a plausible cause; $C053 is the current bus
address, not necessarily the triggering access. The original diagnostic
combined three sticky flags; precise cause needs the expanded diagnostics.

Preserve failing local_io stimulus and strict sticky-error checks. First
identify exact flag, then isolate the mode transition. If metadata is
confirmed, review a coherent per-source-line snapshot of video controls
for address generation, glyph conversion, metadata and display, including
MIXED semantics and prefetch boundaries. Do not suppress fetch_error or
make the CPU wait for blanking as a hardware workaround. Re-run VGA
standalone and integration tests after any reviewed RTL correction.

## 6C-1 corrective change — atomic source-line video controls

Expanded diagnostics confirm fetch_error=1, phase_overrun=0 and
video_underrun=0 at master edge 66928 (last retired $C052).
The fetcher formerly compared width/colour metadata from independently
sampled live switches, while address/glyph generation and display also
used live controls. This is not a CPU/MMU timing violation.

The fetch FSM now captures all eight video controls and glyph flash
state on ST_IDLE -> ST_REQUEST, before requesting word zero, and holds
them for the entire 20-word source line. Effective MIXED selection
uses the captured MIXED bit and the requested source line (>=160).
The memory address, page, glyph conversion, width and colour all use
this snapshot. The completed bank also retains effective LORES metadata;
the pixel pipeline never consults live mode switches. Existing returned
word metadata checks, restart handling and sticky errors remain active.
No changes to apple_system/MMU or the physical CPU cadence.

A soft-switch change cannot affect an already-started fetch or an
already-buffered line. It is visible on the next not-yet-started source
line, potentially later than the next displayed VGA row due to the
two-bank prefetch and two VGA rows per Apple source line. A same-edge
CPU retirement and snapshot use pre-edge switch values (normal
nonblocking assignment semantics).

Standalone midframe_page now checks the exact split, with no excluded
pixels; new midline_modes changes mode during a source-line fetch
(TEXT -> DHGR -> HGR -> DLORES -> TEXT). At active VGA row 200, x=100,
source line 76 is displayed and 77 is being fetched. The first new
source line is 78 (VGA row 204); compare all pixels in both the transition
and settled frames. Keep the original integration.local_io stimulus
and assertions unchanged: the real CPU switch accesses must pass.
Re-run the 33 standalone cases and all four integrated cases, both
master clocks, with the existing profile matrix at sign-off.
Implementation is pending compilation and execution on devel.

## Phase 6C-1 acceptance — 2026-12-15

Owner confirmed all tests passed after corrective commit
`c53d27b31383eee98b8df653de759a672d294de3`, including the original
local_io finding and the directed line-snapshot regressions. No exact
execution transcript was supplied in chat; do not invent per-profile
counts. Phase 6C-1 is accepted by owner. Expected default full-run total
after the new video case is 161 (120 system, 33 VGA, 8 integration).

## Phase 6C-2 implementation checkpoint

Five additional integration cases cover CPU all-bank mapping, real
SPI-mapped and direct DMA, CPU/DMA data/instruction-cache coherence, and
halted legacy IOMEM peripherals. The accepted Phase 6B SpiController
source is built unchanged via a minimal Driver adapter. Its read()
advances neutral CPU transactions while running or real master edges
while halted. HALT acknowledgement follows actual CPU retirement;
release requires deasserted request and real physical fall. Stale CPU
pins are intentionally destructive while halted to catch ownership leaks.

All expected memory effects are checked against real SDRAM command pins,
including exact byte address/DQM/data, no duplicate or unsolicited
writes, cache-fill physical word address and expected hit/miss counts.
Direct transactions cannot commit MMU/IOU oracle state. Mapped
transactions predict from existing references and commit only on
wire-reported completion; time-dependent C019 is not asserted in
mapped DMA (its rise sampling is already checked in local_io).
No internal state or ready/completion is forced. The peripheral test
requires a complete raster while stopped with no CPU-slot traffic.
No production RTL was changed. The default suite now contains nine
integrated cases per clock, expected 171 total executions including
standalone baselines. Compilation/execution pending on devel.
6C-3 pixel verification, 6C-4 stress/reset and 6C-5 boot are not accepted.

## Phase 6C-2 acceptance — 2026-12-15

Owner reported 9/9 integrated tests at each master clock, then full
default regression: 60/60 + 60/60 system, 33/33 VGA, 9/9 + 9/9 integration,
total 171/171. Tested implementation commit
`05133b13bcdcf865589903b209c435045b5bae01`. No RTL correction required.
Phase 6C-2 accepted.

## Phase 6C-3 implementation checkpoint

Five new cases compare complete external VGA captures using the existing
standalone video_reference and character ROM fixture. Test patterns are
generated from the independent reference and loaded only by checked
CPU or SPI DMA writes. Effective modes are selected by Apple C0xx
transactions. The canonical pin capture and independent raster counter
must both observe complete frames; compare all 307,200 VGA pixels
and all four scaled capture samples per pixel, including borders.

Static cases cover 40/80-column text, ALTCHAR, both pages, 80STORE raw
PAGE2 versus video masking, LORES/DLORES, HGR/DHGR, MIXED40/80 and AN3
inhibiting double hires despite 80COL. Graphics colour is always enabled
by apple_system; standalone monochrome graphics and flash-transition
coverage remain in the standalone suite. Normal all-glyph checks are
bounded to before the first flash transition.

The live case changes actual CPU switches during source-line fetch at
VGA y=200, x approximately 100–123. All switch operations must retire
before the next doubled line; source 77 stays old, source 78 (VGA y=204)
is new. Score exact splits without tolerance or skipped pixels, followed
by settled frames. Active writes change an early and late text row/HGR
line, score the current split and subsequent settled frame; scrolling
uses actual CPU reads then writes. The DMA case fills MAIN text page
through mapped DMA and AUX0 through direct DMA, changes width through
mapped soft switches, checks live mailbox traffic and settled complete
frames while halted and after resume. AUX1–15 isolation checks both
CPU-selected and direct DMA writes. C019 is continuously scored during
CPU frame waits via the existing real-rise assertion.

No production RTL changes. Default full run target: 181 executions
(120 system, 33 standalone VGA, 14+14 integrated). Compilation and
execution pending on devel. Scope is deterministic directed video
verification, not random stress, flash transition via system, full
boot or physical hardware qualification.

## Phase 6C-3 acceptance — 2026-12-15

Owner confirmed the five selected cases followed by 14/14 integration
at 100.7 MHz and 14/14 at 50.35 MHz (CAS 2 / 7812 ns) passed.
Tested implementation commit `0565bb10a15eb93f2e23f2f7d583daec30ff9294`.
No RTL correction required. By agreement, standalone full regression
is deferred to 6C-4; the last full acceptance remains 171/171 at 6C-2.

## Phase 6C-4 implementation checkpoint

Three additional integration cases: stress_mixed, reset_cpu, reset_dma.
The fixed seed 65c02a11 workload counts 50,000 actual selected data
requests (40,000 CPU, 5,000 mapped DMA, 5,000 direct DMA), excluding
configuration, neutral cycles, probes and frame waits. It traverses
all 17 logical banks before boot handoff, exercises hot reads, cache
conflicts, broad non-display RAM, CPU-to-DMA and DMA-to-CPU coherence,
legacy SPI concurrently with running CPU and while halted, and actual
screen updates at bounded blanking checkpoints. Every complete stable
frame is scored against the accepted pixel oracle during traffic.
All prior physical timing, data, write/address, refresh and error
assertions remain enabled.

Reset CPU and DMA scenarios retain the canonical SDRAM allocation
and the assertion-only logical byte scoreboard. Reset clears the
pin model's controller state, VGA capture bookkeeping and reference
MMU/IOU, not memory. For interrupted writes only observed physical
WRITE/DQM/data commits update the expected byte. Check cold cache
fills, boot vector, real ready, no startup replay and retained pixels.
DMA interruption is timed from the accepted SPI payload-edge schedule
and real CPU fall/rise pins (no internal QUEUED/ARMED signals are
inspected or forced); reset before/after the physical write and with
CS held low through reset. Fresh SPI ownership and transfers follow.

Default regression target is 187 executions. At this gate also run
the separate eight-profile matrix (both clocks x CAS 2/3 x tREFI
7812/1953 ns) of the current 33 VGA and 17 integrated cases: 400
executions, including the default profile overlaps. The optional
stress-only matrix is for fast diagnosis, not full profile acceptance.
Use separate builds, one job, 2 GiB / 64 tasks initially. No production
RTL changes. Compile/run results pending on devel. SDRAM analog
retention and board timing remain outside the functional pin model;
the full bootstrap and hardware CPU remain subsequent gates.

## Phase 6C-4 reset startup observer correction — 2026-12-15

Owner reported 15/17 default-profile integration cases passed at 88e40c36,
including stress_mixed, with reset_cpu and reset_dma both failing the
common "memory command replay during reset startup" assertion. Initial
pixel comparisons had zero mismatches. The observer classified SDRAM
READ commands solely by raw cpu_clk. During SDRAM initialization the
clock already toggles, but the bridge's CPU phase is disabled until
phase_enabled / cpu_ready. Its initial legitimate video read can
therefore occur with raw cpu_clk high, before CPU ownership exists.

Classify CPU-slot READs only when the public cpu_ready and cpu_clk are
both asserted. Score pre-ready READ separately, require the physical
first page-1 video word ($000800), and reject any pre-ready WRITE.
Preserve the original zero replayed CPU READ / zero WRITE check,
require legitimate startup video activity after each reboot and print
the separate counters. This uses public pins only; no DUT timing,
internal state, stimulus, byte scoreboard or RTL changed. Cause is
consistent with both observed failures but requires rerun to confirm.
Re-run both reset cases, then the default suite and timing matrix.

## Phase 6C-4 CPU deadline investigation

Owner confirmed both reset cases passed after 89ca3d5. A subsequent
17-case profile failed cpu_banks and stress_mixed; stress reported
"CPU response missed physical fall" at master edge 2468127, CPU
address $73E2, read, ready=1. The exact clock/CAS/refresh profile and
cpu_banks failure message were not included. Initial stress VGA frame
had zero mismatches. Do not classify this as a harness false positive.

A plausible boundary is the 50.35 MHz 24-clock half-phase with a
timeout refresh preceding a cold CPU read. The controller retains
the captured word until explicit PRECHARGE/recovery completes, then
cache, bridge and system each register the response. At 50.35 MHz,
CAS 2, a refresh launched instead of the queued ACT can shift the
nominal response from approximately rise+17 to rise+24; CAS 3 adds
another clock. This is a derived hypothesis, not a captured trace.
The standalone bridge does not include the integrated system's final
response register. Do not shorten physical SDRAM waits, change phase
cadence, or weaken the falling-edge deadline to obtain a pass.

Add a fixed 64-event history of public phase/ready/core/SDRAM pins
and command sampling edges. Print profile, logical/physical request,
instruction flag, cache-fill count and history relative to CPU rise
on missed completion; retain all existing assertions. No production
RTL changes. Reproduce both failures in the exact failing build and
use command timing to select the smallest reviewed RTL correction.

## Phase 6C-4 refresh collision correction

Owner reproduced both failures at 50.35 MHz/CAS2/1953 ns after
273d757. Default 100.7 MHz/CAS2/7812 ns directed cases passed.
Stress trace: CPU rise 2468103, $73E2, M1=1; REFRESH launch +4,
recovery ends +10, ACT +11, READ sampled +14, PRECHARGE sampled +19,
controller idle +21, bridge phase_ready +23; no CPU completion before
+24. This confirms a fixed-phase deadline miss. The cpu_banks
specific trace was not supplied.

Targeted correction: registered DQ capture pulse separate from
controller physical closure completion. The CPU cache refills on
capture and bridge returns the normal single CPU response then
drains the physical access before accepting another phase. Video
and writes remain closure-based. All SDRAM timing, refresh priority,
CPU cadence and deadline assertions unchanged. Expected response
for the observed collision moves from +24 to +20, CAS3 estimated +21;
not yet measured. Core and MMU benches now score early read data
and physical close independently. Re-run failing integration cases,
both CAS profiles, core/MMU pin-timing suite, default 187 executions
and remaining matrix before acceptance. No local Verilator run.

## Phase 6C-4 acceptance

Owner reported all remaining tests passed on devel after corrective
implementation commit `7ac4c82d0be19d34f0678c490baf28532b71e105`.
The standalone SDRAM run was supplied in full; subsequent acceptance
of the directed reproduction, default regression and extended matrix
was reported collectively by the owner, not as individual raw logs.

- Standalone SDRAM: SDC checks, 11/11 core configurations (13,409
  completions), speed/CAS rejection, 6/6 MMU configurations (10,848
  phase completions), 2,743 early CPU read responses at capture+2,
  zero stretched phases in all six configurations. Refresh limits
  respected; legacy C++ co-simulation model test skipped because its
  source directories are absent.
- Original 50.35 MHz/CAS2/1953 ns cpu_banks and stress_mixed:
  owner-confirmed pass after the production RTL correction.
- Default regression: owner-confirmed all green; configured 187
  executions (120 system, 33 VGA, 34 integration).
- Extended matrix: owner-confirmed all green; configured 400
  executions (33 VGA and 17 integration per each of eight profiles:
  100.7/50.35 MHz, CAS 2/3, tREFI 7812/1953 ns). These runs overlap
  the default regression and are not a count of unique test cases.

Phase 6C-4 accepted. The early read response correction preserves
physical SDRAM closure/refresh timing and the fixed CPU phase
deadline; the regression includes sustained mixed traffic, pixels,
cache coherence, reset recovery and the previously failing profile.
No numerical integrated worst-case response margin is claimed
without the corresponding measured trace. Physical timing/retention
qualification and hardware CPU execution remain outstanding.

Next gate: 6C-5, actual bootstrap through real SDRAM using the existing
software CPU and SPI ROM-download stream; no direct memory preload
or artificial PC handoff.

## Phase 6C-5 implementation checkpoint

Three integrated boot cases use the existing software CPU and production
ROM backing/stream generator, assembling the production slot 7 fixture
with embedded XA. The Phase 5 mailbox service is adapted unchanged in
protocol: it schedules SPI frames using only observed MISO flags and
BOOT_DOWNLOAD opcode. The CPU receives only actual integrated pin
responses and runs from PROM reset vector to first downloaded opcode.
Internal software CPU cycles use the established benign $0200 read.

- boot_download: exact 57,367 envelope/record/END bytes, 57,344 physical
  image writes once each, MAIN $0800 handoff bytes, C046 release once,
  downloaded FFFC/FFFD vector and first opcode, reset register contract,
  complete boot-message VGA pixels, protected post-handoff CPU and DMA
  writes, 61,440-byte direct DMA readback including reserved slot 3.
- boot_truncated: 256 data bytes, bounded wait without handoff, PROM
  remains selected, actual prefix/untouched tail readback and VGA.
- boot_reset_retry: interrupt after 512 committed bytes, real reset
  retaining SDRAM, physical prefix readback, fresh software CPU and
  full production transfer, handoff, VGA and protection/readback.

No production RTL changes, no direct storage access or preload.
Physical writes are scored from sampled SDRAM command/DQM/data;
readback uses normal SPI DMA, not the assertion scoreboard alone.
The independent byte scoreboard never drives pins. No ROM execution
beyond its first opcode is claimed. The existing standalone Phase 5
malformed envelope/header/END tests remain in the regression.
Default suite now 193 configured executions (120+33+20+20).
Extended matrix now 424 executions (33+20 per profile).
Full boot cases are long, with bounded 3600 s CTest timeout and one
build job; run directed default clock first, then both defaults,
then extended profile signoff. Compile/run pending on devel.

## Phase 6C-5 acceptance

Owner reported all tests green on devel following header-isolation fix
`cdee00dfeabc9829b5d2a104a8baf1c5e19de0b1`. The fix keeps instruction
macros private to the software CPU implementation and removes the old
board/model dependency from reusable CPU and ROM download public
headers. Owner confirmation is recorded collectively; individual raw
logs and exact profile counts were not supplied. Phase 6C-5 accepted
for the reported run, including the production bootstrap through the
external-CPU integrated subsystem. The configured default and extended
matrix counts remain 193 and 424 respectively; do not treat these as
individually observed new execution counts.

## Phase 6D — integrate the real hardware CPU (implementation gate)

The existing P65C816 sources in `../rtl_verilog_dev/65C816` are used
unchanged. A new `apple_fpga_cpu_top` instantiates the accepted
`apple_fpga_core` and a production `apple_fpga_cpu_adapter`. The CPU
uses the existing master clock, never a generated CPU clock. Reset is
held until real SDRAM/video initialization is ready, and the first
partial high phase is ignored. Each qualified CPU cycle consumes a
single response and retires on physical falling CE; internal VPA=VDA=0
cycles retire without Apple bus access. VPA && VDA qualifies the
instruction cache. Bank-zero-only CPU addresses are enforced; C073
still selects extended AUX. Nonzero valid CPU address, missing bus
completion or non-advancing CPU causes a sticky error and suppresses
future accesses until reset, never automatic replay of a possible
committed write. WAI/STP and interrupts/native-bank execution are not
qualified by this gate (existing core ABORT implementation is limited).

The subsystem now accepts an explicit core_valid input. A low value
suppresses PROM, MMU/IOU/IOMEM strobes, paddle access, CPU SDRAM select
and CPU response, independent of rw/address. Existing external CPU
tests drive valid continuously, preserving their cycle contract.
Standalone boot-map test additionally exercises invalid cycles with
dangerous IO/ordinary-memory addresses and stale bridge completion.
DMA halt acknowledgement is supplied only by the CPU adapter after
a completed fall, respecting MLB; release follows the actual DMA grant
release on a subsequent fall, with no execution while halted.

Separate opt-in Verilator target hardware_cpu_tests, label phase6d:
- cpu_reset: real reset vectors, first PROM opcode, BOOT_DOWNLOAD
  request, real MAIN message writes, two settled frames and every
  boot-screen pixel while waiting for the controller. Internal cycles
  cause no bus transactions.
- cpu_dma: actual SPI halt request/grant, frozen hardware CPU pins
  and no retire/unsolicited memory traffic, direct DMA byte write/read
  plus boot-message read, release and continued CPU execution.
- cpu_status: fast direct P65C816 pin test (no Apple fabric or boot
  download). PHP, BRK, COP, IRQ, IRQ released during entry, and NMI in
  emulation and all four native M/X combinations. Checks stack status,
  vector pulls, return PC, and status/SP restored by RTI. This covers the
  emulation B-bit mux fix: hardware interrupt pushes B=0, software pushes
  B=1, and native mode pushes the real X flag. Also checks ROM-style
  IRQ discrimination, TSX N/Z and X across emulation and all native M/X
  combinations, and the ProDOS-style TSX/BMI 16-byte stack guard through
  RTI. The TSX result flags must follow the destination index width, not
  the physical 16-bit stack pointer.
- cpu_irq_lc: complete autonomous Apple/SD boot and SPI IRQ through an
  AUX0 language-card vector at $FFFE/$FFFF, handler at $FD04, stacked
  status, stack pointer and return to foreground. Retain this full
  hardware regression alongside the much faster CPU-only test.
- cpu_boot: same production XA/ROM source and wire-only mailbox
  service as 6C-5, exactly 57,367 received bytes, each of 57,344
  physical ROM writes once, excluded slot 3 unchanged, six physical
  handoff bytes, C046 release, downloaded vector and first opcode,
  final Apple mapping and boot VGA pixels. No external CPU stimulus,
  direct SDRAM preload or forced CPU state.

The shared passive pin/raster observers and wire boot protocol were
extracted verbatim for both targets. Full 6C-5 DMA readback, truncation
and reset retry remain external-CPU regression checks; hardware CPU
full ISA, interrupts, WAI/STP, interrupted download and physical
board operation require later gates. Default suite/extended matrix
counts unchanged while this target is opt-in. Compilation and
simulation on devel are pending; do not infer a PASS from implementation.

### Phase 6D first directed result — font fixture correction

Owner supplied the first hardware cpu_reset trace after c5e920a.
The CPU reached the real PROM mailbox wait loop at FFC8--FFCD,
with 50,712 retired phases and no sticky bus_error, phase_overrun,
fetch_error or underrun at master edge 4,934,536. Reset vector/entry,
BOOT_DOWNLOAD request, internal-cycle and physical message-write
checks had already passed by the time the screen checker ran.
The test failed on extra character ROM bytes, before pixel comparison:
the hardware checker allocated 2 KiB while the accepted reference
video::Font and actual charmap.hex both contain exactly 4 KiB.
Use the canonical type and retain the exact-length and pixel checks;
print the first eight mismatches if any. No production RTL change.
Re-run cpu_reset before cpu_dma and cpu_boot. Pixel acceptance is
still pending after this test-fixture correction.

### Phase 6D initial tests and full regression gate

Owner reported the initial directed tests green following font fixture
fix `4c2ba5b5ede8cc0aa8e46ad4168e6fc25346ffff`. Individual test
logs/counts were not supplied in that report. Proceed to full
qualification, not yet final acceptance.

New `integration_verification/run_phase6d.sh` runs all three hardware
CPU cases across both master clocks, both CAS latencies and all three
supported refresh intervals (7812, 3906, 1953 ns): 36 configured
executions. Then the standalone boot map and SDRAM timing verification,
193 default and 424 extended Phase 6C executions. Total 653 configured
CTest executions plus standalone checks; the suites overlap, and
raw logs are required for any numerical timing/coverage claims beyond
the configured count. `--hardware-only` permits directed requalification
without the previous suites. Hardware builds remain opt-in and use
separate directories. No production RTL changes in this runner update.

### Phase 6D simulation acceptance (2026-12-16)

Owner supplied the complete `phase6d-regression.log` from devel after
`afde86cd1651b61719f69f70f8fc4adb5930c4eb`.
Evidence: 3439 lines, 235510 bytes, SHA-256
`f9617def8749f8bbf0821b6816f94d92e14712f972c647efa2a965c4a561654f`.
All 33 CTest summaries and all 653 individual Passed lines were
reconciled; no failed tests. Final runner marker:
`PASS Phase 6D hardware matrix and requested regressions`.

| Group | Observed passed / executed |
| --- | ---: |
| Autonomous hardware CPU, 12 timing profiles | 36/36 |
| Phase 6C default (120 system + 33 VGA + 40 integration) | 193/193 |
| Phase 6C extended (8 × [33 VGA + 20 integration]) | 424/424 |
| Total (overlapping profiles; 116 distinct CTest names) | 653/653 |

Hardware CPU reset, DMA and full production-ROM boot each passed
12/12 (100.7 and 50.35 MHz × CAS 2/3 × tREFI 7812/3906/1953 ns).
The same passed boot assertion checks the 57367-byte wire transfer,
57344 physical ROM image byte writes once each, protected slot-3
hole, handoff bytes, overlay release, downloaded reset vector and
first opcode, final mapping, and boot display pixels. Across the
12 successful boot checks this corresponds to 688128 verified image
byte writes. These are derived from the passed test's assertions,
not separate per-test counter lines in the non-verbose log.

Standalone bootstrap map passed at both clocks, including invalid
CPU bus cycles. SDRAM timing/rating checks, all 11 core profiles
(13409 completions), and all six MMU profiles (10848 phase
completions, 2743 early reads at capture+2, zero stretched phases)
passed. Refresh limits respected in the reported profiles.
The legacy C++ SDRAM model check was explicitly skipped because
rtl_interface/co-simulation sources are absent, as before.

Sum of CTest-reported test times: 3832.74 s (1 h 3 min 52.74 s);
hardware matrix 1467.96 s, default 532.62 s, extended 1832.16 s.
This excludes builds and standalone scripts; times are simulation
wall-clock measurements, not FPGA operating timing.

**Phase 6D accepted for the simulated integration scope.** The
hardware-CPU target is still separate/opt-in. No production RTL
change is needed for this acceptance. Next: select and implement
the physical board integration boundary, Quartus fit and timing
constraints, and real-board bring-up. Full CPU ISA, interrupts,
WAI/STP/native-bank execution, hardware-CPU interrupted download,
physical SDRAM timings/retention, RP2040 firmware communication and
full operating-system boot remain separate qualifications.
