# Apple VGA Verification

Date: 2026-10-16.

Hardware update, 2026-10-19: the SDRAM controller and wrapper now use two
W9825G6KH x16 chips, 32-bit DQ, four DQM signals and single transfers at
CAS 2/grade 6. The detailed measurements below predate that conversion;
see the [current SDRAM reference](../sdram/README.md) and regression output.

The updated complete memory wrapper and separate VGA/MMU integration pass at
both master clocks. Each complete-wrapper case checks fourteen mode/page/region
frames, 491520 address probes and 480 CPU boundary write/read/hit operations,
including readback and hits in both instruction/data caches selected by the
wrapper's new active-high `cpu_m1` input. The MMU captures selection with the
phase; writes invalidate both caches and issue one SDRAM write. Its regression
also checks instruction/data conflicts, all write lanes, changes to live `cpu_m1`,
and reset with both caches populated.
The separate integration checks 3840 packed reads under sustained CPU conflict
misses. The complete-wrapper measurements with CAS 2 are:

| Master | Maximum refresh gap | Largest text/bitmap line fill | Line budget |
|---|---:|---:|---:|
| 100.7 MHz | 7775 ns | 1935 / 1930 clocks | 3200 clocks |
| 50.35 MHz | 7626 ns | 972 / 967 clocks | 1600 clocks |

Strict RTL lint passes at both clocks. The SDRAM suite separately passes
eleven controller and six MMU configurations, the speed/CAS rejection check,
the SDC delay-equation checks and the C++ byte-memory regression. Physical
FPGA timing and RAM inference remain unverified.

Mixed-mode update, 2026-10-21: `SW_TEXT` and `SW_HIRES` replace the former
`_in` ports, and `SW_MIXED` selects text on Apple lines 160..191. The
standalone RGB reference verifies the transition at VGA row 368, both
copies of every Apple line, and all input switch combinations. Eight
additional complete-wrapper frames per clock cover all TEXT/HIRES
combinations at both widths. They verify text-page addressing and glyph
rows during prefetch, four-byte ROM conversion, monochrome output on
all 35,840 text-band pixels, and unchanged graphics above the boundary.
The line-160 request must begin before that line reaches the display.

Flash and co-simulation update, 2026-10-28: `apple_vga_memory` now generates
its flash state internally from VGA VSYNC, toggling every 15 frames for a
full cycle every 30 frames (approximately 2 Hz). The wrapper no longer takes
a `flash_clk` input. At both master clocks, the complete-wrapper test now
checks 44 frames across fourteen mode/page/region cases, including 31
consecutive text frames to verify both flash transitions and glyph rendering.
Both public VGA controllers expose registered `vga_pixel_ce` alongside
settled RGB/sync/DE updates; raster tests verify its phase, cadence and reset.
The C++ observer uses this strobe instead of a clock divider. Its port-fixture
test checks all 640 x 480 pixels, including line starts/ends, constant black,
falling-edge calls, partial-frame rejection and reset recovery at both pixel
cadences. The observer also compiles against the generated Verilator header.

Independent text width update, 2026-10-29: the complete wrapper now takes
`SW_80COL`. Effective `SW_TEXT`, after the mixed-mode override, selects
`SW_80COL` for text or `dhires_enable` for graphics. The complete-wrapper
regression passes 52 frames across 22 scenarios at each master clock,
including every TEXT/HIRES combination with all four independent width
settings. It checks request metadata, the displayed width throughout each
image line, and all mixed text-band RGB pixels. This includes 280-pixel
HIRES followed by 80-column text and the reverse width combination, with
line-160 prefetch occurring before the preceding graphics has finished.
Strict RTL lint and compilation of the simulator interface against the
new generated model header also pass. Run
`bash verilog/apple_vga/tests/run_vga_tests.sh --memory-only` for these
RTL and integration checks.

## Outcome

RTL and the Phase 1 simulation harness are implemented under this directory,
using aligned declarations, ports, assignments, and instances consistent
with the existing SDRAM MMU bridge. SDRAM/MMU/cache/LCD RTL was not changed.

Strict Verilog-2005 lint and all eight timed simulation configurations pass:
text conversion, standalone VGA, legacy MMU integration, and the complete
video/memory controller, each at 100.7 MHz and 50.35 MHz.
Full Phase 1 acceptance remains incomplete because synthesis RAM inference
and board-specific FPGA timing analysis are unavailable. Automated LORES
and legacy RGB model checks now pass. Visual image-corner review and
exhaustive artifact-pattern acceptance remain deferred to Phase 2.

Reproduce the checks from the workspace root:

```sh
bash verilog/apple_vga/tests/run_vga_tests.sh
```

The run uses Verilator 5.041 devel, assertions, timed SystemVerilog fixtures,
and C++20. Builds are temporary. No FPGA board was used.

## Assigned Checklist

Identifiers refer to section 12 of the [design document](design_document.md).

| Group / Items | Result | Evidence |
|---|---|---|
| Raster And Packing 1 | PASS | Both divider profiles; pixel and CPU edge-enable cadence |
| Raster And Packing 2 | PASS | Single `posedge clk` RTL, stable RGB/sync between enables, 17,500 CPU periods/frame |
| Raster And Packing 3 | PASS | Independent 800 x 525 counter model and registered negative sync/DE intervals |
| Raster And Packing 5 | PASS | All 192 source lines, 20 words each, ordered one-time fills |
| Raster And Packing 6 | PASS | 1,792 walking-bit/position probes for both widths and all four input bytes |
| Fetch, Enables, And Integration 1 | PASS | Deterministic pseudorandom provider capture/response delays relative to CPU/pixel enables; first-edge completion |
| Fetch, Enables, And Integration 2 | PASS | Held-request stability, independent width/colour metadata, one outstanding word, response accounting and display-bank write exclusion |
| Fetch, Enables, And Integration 3 | PASS | Each healthy frame fetches 3,840 words and replays each source line twice |
| Fetch, Enables, And Integration 4 | PASS | Reset in flight plus complete post-reset frame, stale frame drain, duplicate/unsolicited response, mode mismatch and late fill |
| Fetch, Enables, And Integration 5 | PASS | Whole-pair suppression after missing data, sticky underrun, black missing-image output and uninterrupted raster |
| Fetch, Enables, And Integration 6 | PASS | Full 32-bit MMU data scoreboard, one result per request, idle-result discard; LCD packing probes |
| Fetch, Enables, And Integration 7 | PASS in tested traces | Unchanged real MMU/cache/SDRAM, CPU conflict misses, 2,161 refreshes per profile, no overrun/underrun, measured bank deadlines |
| Fetch, Enables, And Integration 8 | PARTIAL / UNVERIFIED | Lint, simulation and enable/reset review pass; RAM inference and FPGA timing cannot be run here |
| Raster And Packing 4 | DEFERRED Phase 2 | Image corners, visible margins/alignment and doubled-row appearance |
| Native LORES | PASS | 114,688 byte/nibble/palette probes per profile, frame-wide RGB comparisons, all switch combinations |
| Mixed graphics/text | PASS | Apple line 160 / VGA rows 368..431, separate fetch/display decisions, both widths and all TEXT/HIRES combinations |
| Text conversion | PASS | 8,388 requests per profile; all codes, rows, alternate/flash states, atomic output, four ROM reads and bypass |
| Complete video/memory integration | PASS in tested traces | Fourteen frames per profile, 491,520 address probes, 480 CPU boundary write/read/hit operations, actual SDRAM refresh and reset recovery |
| Colour 1..8 | PARTIAL / Phase 2 remaining | Frame-wide legacy mono/HGR/DHGR model comparisons; exhaustive artifact patterns and visual acceptance remain deferred |

Reading raw stored/replayed words checks Phase 1 packing and ownership;
it does not stand in for RGB comparisons or visual image-placement review.

## Simulation Results

### Unit Cases

Both 100.7 MHz and 50.35 MHz cases pass three healthy frames, including
one full frame after an in-flight reset. Additional fault probes exercise
held requests with delayed responses, first-edge completion, a request
held across frame restart, missing lines, duplicate/unsolicited responses,
changing line modes, and late fills. Requests remain asserted until
`video_data_valid` completes them; there is no separate acceptance signal.
The RAM is not reset; validity and ownership protect against old contents.

At each master clock profile, 114,688 LORES probes sweep all 256 byte
values in each of four byte positions, both nibbles, both widths, and
every position within a packed word. This covers bit 7 as colour data,
MAIN-only standard LORES, and all 32 bits in double LORES.

An independent raster-coordinate RGB reference checks every output pixel
of each healthy frame, including image boundaries, eight-row nibble
selection, word transitions, and the original output latency. Switches
change during lines to exercise all four `SW_TEXT`/`SW_HIRES`
combinations; legacy line metadata covers monochrome, HGR, and DHGR.
One healthy frame keeps `SW_MIXED=0`; the next enables mixed mode, as
does the recovery frame after reset. Mixed pixels must use monochrome
glyph bits even when the response colour enable is high.
Every LORES colour must be observed for each width/nibble combination.
The original artifact palette is checked separately from the requested
LORES palette, including the two distinct LORES greys.

`dhires_enable` and `color_enable` are separate one-bit ports and metadata
registers throughout the renderer, adapter, and complete controller.
Dedicated valid fills verify all four enable combinations are captured
and published independently. Separate malformed fills change only
`dhires_enable` or only `color_enable`; each must invalidate the line,
set `fetch_error`, and suppress display. Full-frame RGB references retain
coverage of all four monochrome/HGR/DHGR width/colour combinations.

### Actual MMU And SDRAM Cases

The integration fixture instantiates the unchanged MMU/cache/SDRAM RTL
and the repository's independent H57V2562GTR pin model. It sets
`CLOCK_HZ` to the actual PLL profile, CAS=3, and a legal 200 us power-up
delay. CPU reads alternate conflicting cache lines, so every tested CPU
read misses. Fixture-only linear addresses supply distinguishable words;
this is not an Apple address-translation implementation.

Both new mode inputs are held high in this fixture, retaining the legacy
integration baseline. LORES RGB acceptance uses the unit fixture's
controlled packed-word provider.

| Measurement | 100.7 MHz | 50.35 MHz |
|---|---:|---:|
| Matched packed VGA results | 3,840 | 3,840 |
| Completed CPU conflict misses | 17,289 | 17,288 |
| Discarded mandatory idle video reads | 13,450 | 13,449 |
| Runtime SDRAM refreshes | 2,161 | 2,161 |
| Largest CPU response observed by synchronous monitor | 22 clocks | 20 clocks |
| Available clocks per half-phase | 48 | 24 |
| Largest steady-state source-line fill | 1,924 clocks | 970 clocks |
| One-line-ahead refill budget | 3,200 clocks | 1,600 clocks |
| Sticky phase overrun / video underrun / fetch error | None | None |

The measured response includes the edge on which a synchronous consumer
observes the registered MMU result. Startup fill includes SDRAM power-up
and is excluded from the steady-state refill metric, but still must finish
before the first Apple line: the no-underrun check covers that deadline.

The fixture holds the initial MMU phase low until initialization and its
mandatory first read complete, then starts forwarding full CPU phases on
a rising enable. There is no runtime phase stretching. This startup
qualification is required of the system wrapper; an earlier free-running
startup probe exposed a partial-first-phase overrun at 50.35 MHz.

These simulations exercise the actual refresh timer and device timing
checks over a full frame. They do not prove every possible arbitration
stall or analogue board delay.

### Text Conversion Cases

[video_data_tb](tests/video_data_tb.sv) uses the supplied character ROM
and an independent arithmetic ROM-address reference. Each profile checks
8,192 text requests covering every character code, all eight glyph rows,
both alternate-character states, and both flash states. Another 192
requests cover all three non-text switch combinations; four requests
verify recovery after reset in each of the four ROM-read cycles.

Checks require AUX, MAIN, AUX+1, MAIN+1 read order, exactly four synchronous
ROM reads for text and none for bypass, one completion pulse per held
request, no partial output changes, first-edge/delayed input data, captured
controls, ignored unsolicited input, and no repeated acceptance while a
completed request or its input-valid remains high.

### Complete Video And Memory Cases

[apple_vga_memory_tb](tests/apple_vga_memory_tb.sv) instantiates the real
[wrapper](apple_vga_memory.v), unchanged MMU/cache/SDRAM RTL, and the same
independent delayed-pin SDRAM model. No adapter/address/text connections
are supplied by the fixture; those are the implementation under test.

Per profile, 491,520 arithmetic address probes cover all sixteen regions,
both pages, both HIRES states, both character-row enable states, every
source line, and every word. Six healthy frames exercise 40-column text,
80-column text with alternate/flash/page 2, double LORES, HGR, DHGR, and
full-screen text with both `SW_TEXT` and `SW_HIRES` set. Sixteen further frames
enable `SW_MIXED` across every TEXT/HIRES combination and all four
independent `SW_80COL`/`dhires_enable` combinations,
using both pages and alternate/flash states. An independent raw-memory
scoreboard checks each SDRAM word, and a character-ROM reference checks every rendered word
and its synchronous replay. Converted text metadata must force
`color_enable=0`. Effective `SW_TEXT` selects `SW_80COL` for text width
or `dhires_enable` for graphics width. Both metadata outputs are checked
against the independent request controls on every rendered result.
The displayed width is checked on every image pixel, including graphics
still being displayed while line 160 is prefetched. The mixed text-band
RGB reference uses `SW_80COL` independently of the graphics width.

Each frame requires exactly 3,840 raw and rendered results. Text frames
require exactly 15,360 ROM reads; graphics frames require zero. Mixed
graphics frames require exactly 2,560 ROM reads for 32 source lines.
Checks include held-request stability through ROM conversion, no duplicate raw
fetches, mandatory idle-result filtering, all 192 source lines fetched
once and replayed twice, bank write exclusion, raster and enable timing,
17,500 CPU periods/frame, output stability between pixel enables, and no
video underrun, fetch error, or CPU phase overrun.

Reset interrupts ROM reads or memory transactions between scenarios;
the following scenario must complete a healthy frame after reinitializing.
An additional 480 CPU transactions write, read back, and hit both caches at
offsets `00000`, `0FFFF`, `10000`, `1FFFF`, `20000`, and `FFFFF` in every
1 MiB region. Their independent byte-address scoreboard verifies the
first-128-KiB interleave, unchanged higher offsets, physical byte lanes,
and cached readbacks while VGA continues running.

| Complete-Wrapper Measurement, Per Healthy Frame | 100.7 MHz | 50.35 MHz |
|---|---:|---:|
| Matched raw/rendered words | 3,840 / 3,840 | 3,840 / 3,840 |
| Completed CPU conflict misses | 17,289 | 17,288 |
| Runtime SDRAM refreshes | 2,161 | 2,161 |
| Largest runtime refresh gap | 7,626 ns | 7,626 ns |
| Largest steady text-line fill | 1,930 clocks | 976 clocks |
| Largest steady graphics-line fill | 1,925 clocks | 971 clocks |
| One-line-ahead refill budget | 3,200 clocks | 1,600 clocks |
| Sticky overrun / underrun / fetch error | None | None |

The complete-wrapper tests are Phase 1 protocol, memory, timing, and
packing evidence, not visual font/image acceptance or a proof of all
possible live soft-switch changes. Existing standalone RGB comparisons
remain separate evidence; Phase 2 visual/exhaustive-pattern gates are
not marked complete by these wrapper tests.

## Remaining Phase 1 Gates

No `yosys`, `quartus_sh`, or `quartus_sta` executable is installed in this
environment, and no board project/pin-delay constraints were supplied.

- Confirm the common-clock 40 x 32-bit simple dual-port array infers the
  intended FPGA memory resource, with no array-wide reset or write/read
  bank collision.
- Confirm the initialized 4,096 x 8-bit synchronous character ROM infers
  the intended FPGA resource with the actual ROM file included in synthesis.
- Constrain the actual PLL master, board RGB/sync outputs, and existing
  SDRAM clock/control/DQ paths; run synthesis and static timing at the
  selected frequency. Do not mark these gates passed from simulation.

These gates remain Phase 1, not silently deferred to Phase 2. Their
absence prevents a complete Phase 1/hardware-readiness claim.
