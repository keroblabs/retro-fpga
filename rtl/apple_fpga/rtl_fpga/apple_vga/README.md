# Apple IIe RGB444 VGA Controller

Verilog-2005 implementation of the [design document](design_document.md),
with a standalone renderer and an integrated video/memory controller.
All internal registers use one
PLL master clock; the VGA pixel rate is 25.175 MHz through clock enables.
The memory wrapper connects separate instruction/data caches through the MMU.

## Status

- Strict RTL lint passes at 100.7 MHz and 50.35 MHz.
- Phase 1 unit and real-MMU/SDRAM simulations pass at both frequencies.
- Text conversion and complete video/memory Phase 1 simulations pass at
  both frequencies, including both text widths and all 16 memory regions.
- Phase 1 synthesis RAM inference and board-specific FPGA timing remain
  unverified: synthesis/Quartus tools and board constraints are unavailable.
- Native 40/80-column LORES, its complete RGB444 palette, both nibbles,
  and legacy-mode RGB reference comparisons pass at both frequencies.
- Mixed graphics/text switches at Apple source line 160, including
  prefetched text addresses, glyph conversion, and both scaled display rows.
- Phase 2 visual image-placement and exhaustive artifact-pattern acceptance
  remain deferred.

The colour hardware is implemented; deferring Phase 2 does not replace
it with a monochrome-only implementation. See the
[verification report](verification_report.md) for the exact acceptance scope.

## Commands

Run from the workspace root:

```sh
bash rtl/apple_fpga/rtl_fpga/apple_vga/build.sh
bash rtl/apple_fpga/rtl_fpga/apple_vga/tests/run_vga_tests.sh
```

The build entry point performs strict lint. The test runner builds in a
temporary directory, runs both clock profiles, and removes generated files.
Use `--unit-only`, `--text-only`, `--mmu-only`, `--memory-only`, or
`--lint-only` to select a focused check. The default runs all eight timed
configurations: text, renderer, legacy MMU integration, and the complete
video/memory controller, each at both master clocks.
`VERILATOR_BIN` can select another Verilator executable. Timed tests use
the repository's C++20 Verilator build convention.

## Files

| Source | Purpose |
|---|---|
| [apple_vga.v](apple_vga.v) | Public top level and three-stage pixel/sync pipeline |
| [apple_vga_memory.v](apple_vga_memory.v) | Complete VGA, address, text ROM, adapter, and SDRAM/MMU wrapper |
| [video_addr_gen.v](video_addr_gen.v) | Apple text/LORES/HIRES addressing and glyph row selection |
| [video_data.v](video_data.v) | Four synchronous character-ROM reads or unchanged graphics bypass |
| [apple_vga_clock_enables.v](apple_vga_clock_enables.v) | Shared divider and registered CPU waveform |
| [apple_vga_timing.v](apple_vga_timing.v) | 800 x 525 VGA raster |
| [apple_vga_fetch.v](apple_vga_fetch.v) | Requests, bank ownership, tags and diagnostics |
| [apple_vga_line_buffer.v](apple_vga_line_buffer.v) | Common-clock 40 x 32-bit simple dual-port RAM |
| [apple_vga_unpack.v](apple_vga_unpack.v) | LCD-format bit ordering and cross-word context |
| [apple_vga_lores.v](apple_vga_lores.v) | LORES byte/nibble selection and separate RGB444 palette |
| [apple_vga_artifact.v](apple_vga_artifact.v) | Logical HGR and DHGR colour-index decoding |
| [apple_vga_palette.v](apple_vga_palette.v) | Fixed RGB444 palette |
| [apple_vga_mmu_adapter.v](apple_vga_mmu_adapter.v) | Adapter to the existing MMU phase interface |
| [tests/apple_vga_tb.sv](tests/apple_vga_tb.sv) | Packing, LORES and legacy RGB, raster, and protocol-fault tests |
| [tests/apple_vga_mmu_tb.sv](tests/apple_vga_mmu_tb.sv) | Phase 1 real-MMU and pin-level SDRAM tests |
| [tests/video_data_tb.sv](tests/video_data_tb.sv) | All character codes/rows, ROM controls, bypass, and reset tests |
| [tests/apple_vga_memory_tb.sv](tests/apple_vga_memory_tb.sv) | Complete-controller Phase 1, all-region address and CPU boundary tests |

## Complete Video And Memory Controller

Instantiate [apple_vga_memory](apple_vga_memory.v) to connect the existing
SDRAM MMU bridge, CPU instruction/data caches, address generator, character renderer, fetch
adapter, and VGA renderer. The standalone `apple_vga` interface remains
available. The SDRAM interface uses two parallel W9825G6KH x16 chips,
`SD_data[31:0]`, four `SD_dqm` pins and single 32-bit reads. Defaults are
100.7 MHz, grade 6 and CAS 2; see the [SDRAM timing reference](../sdram/README.md).

The wrapper exposes the bridge's 24-bit CPU byte interface, SDRAM pins,
`phase_ready`, `phase_overrun`, `DEBUG_refresh`, and `DEBUG_active`, plus
VGA RGB/sync/DE, `vga_pixel_ce`, video diagnostics, CPU clock enables,
and `cpu_ready`. `v_blanking` reports vertical blanking across complete
lines (VGA rows 480–524), independently of horizontal blanking.
The [SoC top](../apple_soc_top/README.md) connects P65C816, CPU address
translation, soft switches, boot PROM, SPI and UART to this wrapper.
It passes through `CLOCK_HZ`, `BORDER_RGB`, `POWERUP_DELAY_US`,
`CAS_LATENCY`, `T_REFI_NS`, `CACHE_INDEX_BITS`, and `SPEED_GRADE`. Set `CHAR_ROM_FILE`
to the character ROM's `$readmemh` hexadecimal file; its default is
`./charmap.hex`, resolved relative to the build/simulator working directory.
Tests explicitly use the provided [character ROM](charmap.hex).

| Input | Meaning |
|---|---|
| `SW_TEXT`, `SW_HIRES` | Text conversion only for `1,0`; LORES for `0,0`; otherwise raw bitmap data |
| `SW_MIXED` | On Apple lines 160..191, force effective `SW_HIRES=0`, `SW_TEXT=1`; otherwise preserve both inputs |
| `SW_PAGE2` | Select the second Apple text/LORES or HIRES page |
| `SW_ALTCHAR` | Character-ROM bank selection, captured with each request |
| `SW_80COL` | Width when effective `SW_TEXT=1`: `0` selects 40 text columns, `1` selects 80 |
| `dhires_enable` | Graphics width when effective `SW_TEXT=0`: `0` selects 40 LORES columns or 280 bitmap pixels, `1` selects 80 LORES columns or 560 bitmap pixels |
| `color_enable` | Bitmap artifact colour when high, monochrome when low; forced low for converted text and ignored by native LORES |
| `mem_instance[3:0]` | Select the video memory's 1 MiB region, 0..15 |
| `cpu_addr[23:0]` | MMU-translated CPU byte address; already includes its region |
| `cpu_sdram_n` | Active-low CPU SDRAM select; high completes the CPU slot without cache/SDRAM access or read data; video/refresh continue |
| `cpu_rw`, `cpu_wdata` | Selected CPU phase: `1` reads a byte, `0` writes a byte |
| `cpu_m1` | Active high selects instruction reads; low selects data reads; writes always use data and invalidate both caches |

Supply the raw soft-switch inputs. The wrapper applies mixed mode to
`fetch_apple_line` for memory addressing, glyph conversion, width, and colour
metadata. The VGA renderer applies it independently to the displayed
Apple line, so prefetching text cannot change the preceding graphics rows.
With the 48-row top border and 2x vertical scaling, Apple line 160 starts
at VGA row 368; the four text rows occupy VGA rows 368..431 inclusive.
`SW_MIXED=0` preserves the input modes throughout all 192 source lines.
The effective text switch selects `SW_80COL` or `dhires_enable` before
request metadata is captured. For example, with `SW_TEXT=0`, `SW_HIRES=1`,
`SW_MIXED=1`, `dhires_enable=0`, and `SW_80COL=1`, lines 0..159 use
280-pixel HIRES and lines 160..191 use 80-column text. Each buffered line
retains its own width while later lines are prefetched. The standalone
`apple_vga` interface still receives the selected width as `dhires_enable`
response metadata.
All inputs must be synchronous to `clk`. Keep fetch-related controls stable
for each request and both enables consistent across a source line.

The wrapper generates `flash_clk` internally from the falling edge of
the registered VGA VSYNC. It toggles every 15 frames, giving a complete
cycle every 30 frames (about 2 Hz at the 59.94 Hz raster rate). Reset clears
the frame divider and flash state. The character renderer captures this
state with each request; all sequential logic continues to use `clk`.

The address generator emits the already interleaved physical video
address; it must not pass through the CPU shuffle again. For CPU traffic,
the MMU interleaves only region offsets `0x00000..0x1FFFF`
within each of the sixteen 1 MiB regions. The first 64 KiB is MAIN and
the next 64 KiB AUX. Region offsets `0x20000..0xFFFFF` pass through
unchanged. Video requests bypass the CPU cache and its address shuffle.

`cpu_m1` is captured with the address/direction at CPU-phase acceptance.
`CACHE_INDEX_BITS` applies to each cache, giving 1 KiB instruction and 1 KiB data
by default. A CPU write invalidates both at the translated physical index and
generates one SDRAM write, keeping later instruction reads current.

The wrapper holds the MMU phase low through SDRAM initialization and its
first mandatory read, then enables normal phases on a CPU rising enable
with `phase_ready` high. Hold the external CPU in reset until `cpu_ready`;
present a benign read (`cpu_rw=1`) and valid address during startup. Normal
CPU/video phases are not stretched. `phase_overrun` reports a missed
fixed half-phase deadline, and `SD_ready` alone is not CPU-release ready.

## Character Conversion

[video_data](video_data.v) accepts one level-held `fetch_req` at a time.
It snapshots text/HIRES, alternate-character, flash, and character-row
controls at the first request edge, and waits for `video_data_valid_in`.
The response may arrive on that first edge or later.

For text (`SW_TEXT=1`, `SW_HIRES=0`), four consecutive synchronous
ROM reads convert AUX, MAIN, AUX+1, and MAIN+1 in that order. The original
12-bit ROM address equation is preserved. A final drain cycle captures
the fourth ROM result; the complete packed output and a one-clock
`video_data_valid_out` pulse appear five master-clock periods after input
data acceptance. `video_data_out` retains its previous complete word
until then. All other modes bypass the ROM and complete on the input
acceptance edge without changing any of the 32 data bits.

Hold the request through completion and drop it for at least one clock
before the next request. The renderer and MMU adapter each suppress
repeat acceptance while the same request remains high. There is no
cancellation other than reset; reset discards incomplete conversions.

## Clock And Reset

Set `CLOCK_HZ` to `100_700_000` (default) or `50_350_000` and supply
that PLL clock on `clk`. Set the existing MMU `CLOCK_HZ` to the same
value and use CAS latency 2 with the confirmed W9825G6KH grade-6 parts.
There is no independent pixel clock input.

| Quantity | 100.7 MHz Master | 50.35 MHz Master |
|---|---:|---:|
| Pixel-enable interval | 4 clocks | 2 clocks |
| CPU phase duration | 48 clocks | 24 clocks |
| CPU period | 96 clocks | 48 clocks |

The CPU rate is 1.048958333 MHz, approximately 953.326713 ns per period.
Use the CPU enables for internal CPU-side logic; do not use the exported
`cpu_clk` waveform as an internal generated clock. Assert reset while the
PLL is unlocked; release it synchronously to `clk`.

RGB and active-low sync update only on a pixel enable. The 560 x 384
Apple image occupies active coordinates x=40..599 and y=48..431. Each
native source line is replayed twice. Outputs are four bits per RGB
channel. `BORDER_RGB` is a 12-bit parameter, black by default.

## VGA Output Observation And Planned SDL Interface

`vga_de` is a registered **full-raster active-video qualifier**:
high for all 640 pixels of active lines 0..479, including the black or
programmable-colour borders around the Apple image, and low during
every porch and sync interval. `vga_hsync_n` is low for pixel
positions 656..751 of every 800-pixel line; `vga_vsync_n` is low for
lines 490..491 of every 525-line frame. RGB444, DE and the
active-low syncs share the same three-stage registered pixel pipeline.

Both `apple_vga` and `apple_vga_memory` expose `vga_pixel_ce`, a registered
one-master-cycle strobe asserted alongside each RGB/sync/DE update. It is
low during reset and between updates, and pulses during both active video
and blanking. After each rising-edge `eval()`, capture the settled public pins
only when `vga_pixel_ce` is high. No host clock divider or phase tracking
is needed, at either supported master clock. This is an observation signal,
not a generated clock or a physical VGA monitor pin.

The [C++ VGA observer](../verification/rtl_interface/rtl_model_vga.cpp)
uses this strobe to retain all 640 x 480 active RGB444 pixels, including
the first pixel of each line, and invokes its callback for complete frames.
Call `rtl_vga_bus_process()` once after each rising-edge `eval()`;
falling-edge calls are ignored. Reset discards a partial capture.
Use `vga_de` to delimit the 640 captured pixels per active line,
HSYNC/VSYNC for timing checks and frame synchronisation, and convert
RGB444 to SDL RGB888/ARGB8888. SDL presentation is **not implemented yet**;
see [the design's signal timing and capture contract](design_document.md#43-pixel-accurate-external-observation-contract)
and [future SDL objective](design_document.md#112-future-objective-vga-signal-to-sdl-co-simulation-adapter).
Legacy `co-simulation/sdl_library/` components may be reused.

## Fetch Contract

Requests and responses use `clk`. Both `fetch_req` and `video_data_valid`
are active-high. The VGA holds `fetch_req`, `fetch_apple_line`, and
`fetch_word` until a rising edge with `video_data_valid` high. Exactly one
request is outstanding. The provider must capture each held request only
once and return one clock of `video_data_valid`, together with the 32-bit
data and separate one-bit `dhires_enable` and `color_enable` metadata.
The earliest response is the first rising
edge with `fetch_req` high. The request drops after completion and stays
low for at least one master clock before the next request. Unsolicited
or duplicate responses are errors. There is no response backpressure.

The requested line is 0..191 and word is 0..19. Payload bytes are:

```text
{MAIN+1, AUX+1, MAIN, AUX}
```

When either effective `SW_TEXT` or `SW_HIRES` is high, the low seven bits of
each byte are pixels, LSB first. `dhires_enable=0` selects 280 pixels and
`dhires_enable=1` selects 560. `color_enable=0` selects monochrome;
`color_enable=1` selects HGR at 280 pixels or DHGR at 560 pixels.
In 280 modes each MAIN pixel occupies two output positions. Preserve MAIN
bit 7 for HGR colour selection; it does not delay or shift the VGA stream.
Both enables are metadata for a whole source line and must each agree
across its 20 words. Either enable changing invalidates the fill.

One packed MMU read supplies 28 positions while one CPU period consumes
24 positions. Two raw line banks preserve the spare bandwidth and replay
each line without a second fetch. Missing or invalid lines remain black;
sync never waits for memory. `video_underrun` and `fetch_error` are sticky
until reset. Outstanding requests drain before frame restart.

## LORES Selection

Connect `SW_TEXT`, `SW_HIRES`, and `SW_MIXED`. Native LORES is
selected only when both effective text/hires controls are low; any other
combination retains the existing bitmap/monochrome/HGR/DHGR path and its
original palette.
In the mixed text band, the renderer selects monochrome packed glyph
pixels. A standalone memory provider must apply the same line-160 override
to its requested addresses and glyph conversion using `fetch_apple_line`;
the complete wrapper already implements this.
The inputs use the `clk` domain and are sampled on `pixel_ce`, with the
same three-stage output pipeline as RGB, sync, and display-enable.

LORES keeps the packed byte order above. Each byte's bits `3:0` select
the upper block colour and bits `7:4` the lower block colour. The displayed
`apple_line[2]` selects the lower block; each block is four source rows,
or eight VGA rows, high. Memory addressing and supplying raw LORES bytes
remain the external provider's responsibility.

`dhires_enable` selects the width; `color_enable` does not affect LORES:

| `dhires_enable` | Columns | Bytes Displayed Per Word | VGA Block Size |
|---|---:|---|---|
| `0` | 40 | MAIN, MAIN+1 | 14 x 8 pixels |
| `1` | 80 | AUX, MAIN, AUX+1, MAIN+1 | 7 x 8 pixels |

Both nibbles are used in every displayed byte, including bit 7. Double
LORES uses all 32 packed bits; standard LORES ignores AUX bytes.
The separate palette exactly matches the RGB444 values in
[design section 6.1](design_document.md#61-native-lores).
Fetch sequencing, line-latched enables, black missing-image output,
and border/blanking behavior are unchanged.

## Existing MMU Adapter

The optional adapter captures each held request once and completes it with
`video_data_valid`. The external address translator supplies
`translated_video_addr` and the matching `translated_dhires_enable` and
`translated_color_enable` while `fetch_req` is high. The adapter captures
both enables with the request and returns them with its data response.
There is no Apple memory address calculation in the
VGA RTL.

Connect adapter `mmu_ready` to MMU `SD_ready`, not to `phase_ready`.
Connect `mmu_cpu_done`, the full video result, and video-valid from the MMU.
Both the adapter and MMU must see the same qualified `cpu_phase`.
The adapter forwards only video results owned by a pending VGA request
and discards mandatory video reads issued while VGA is idle.

During startup, hold MMU phase low and keep the CPU core in reset. Wait
for SDRAM initialization and the initial mandatory video transaction to
complete, then enable phase forwarding on a CPU rising enable when
`phase_ready` is high. The
[integration fixture](tests/apple_vga_mmu_tb.sv) demonstrates this parent-level
startup qualification. It does not stop VGA counters or modify SDRAM/MMU RTL.
Starting the first access partway through an already-running half-phase
can otherwise cause a startup `phase_overrun`.

Once running, preserve the existing `phase_ready` contract. The tested
real-refresh traces required no runtime phase stretching at either clock
profile; this is not an exhaustive proof of all possible system stalls.
