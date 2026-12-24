# Apple IIe RGB VGA Controller Design

Status: RTL implemented. Phase 1 lint and simulation pass at both PLL
frequencies; native LORES, legacy RGB model comparisons, four-read text
conversion, and the complete video/memory wrapper also pass.
Synthesis RAM inference and board-specific FPGA timing remain unverified.
Phase 2 visual review and exhaustive artifact-pattern acceptance remain
deferred. See the [verification report](verification_report.md).

## 1. Purpose And Scope

Create a standalone Apple IIe pixel-stream renderer for standard 640 x 480
VGA at a 25.175 MHz pixel rate derived from a shared PLL master clock.
Preserve the packed-word order,
image size, margins, and source-coordinate fetch interface of the
[LCD controller](../lcd_controller/README.md), but replace its dual-scan
monochrome interface with a single progressive RGB raster.

The controller will:

- Display 192 Apple source lines twice each, centred vertically.
- Display 280-pixel input at twice its native width, or 560-pixel input
  at its native width, centred horizontally.
- Decode Apple IIe HGR artifact colour, including MAIN byte bit 7.
- Decode Apple IIe DHGR colour from the continuous AUX/MAIN bitstream.
- Decode native 40/80-column LORES colour nibbles with a separate RGB444 palette.
- Provide monochrome bypasses for both widths and externally rendered text.
- Request packed words using `fetch_apple_line` and `fetch_word`.
- Buffer complete source lines so memory/CPU timing cannot move VGA sync.

For standalone `apple_vga`, memory addresses, pages, bank selection,
and character rendering remain external. The packed
input format is fixed by the LCD contract in section 6, not an unresolved
external format. Raw character codes still require external glyph rendering.
LORES colour bytes are decoded directly when both effective `SW_TEXT` and
`SW_HIRES` are low; otherwise the original bitmap contract applies.
`SW_MIXED` forces text on displayed Apple lines 160..191.

The optional [complete controller](apple_vga_memory.v) integrates
[Apple address generation](video_addr_gen.v), [character conversion](video_data.v),
the existing adapter, and the SDRAM MMU bridge. It supplies the renderer's
packed input, applies mixed mode to fetch addresses and glyph conversion,
and qualifies CPU startup. The raw soft switches and external CPU remain
platform responsibilities; see section 11.1.

This is an Apple IIe design, not an Apple IIgs renderer. There is no SHR,
SCB, programmable IIgs palette, IIgs register interface, or IIgs monochrome
policy. Apple soft-switch side effects and their coordination with buffered
fetches remain external.

## 2. Design Decisions

1. Use one PLL master-clock domain and synchronous VGA/CPU clock enables.
2. Preserve the LCD's 560 x 384 image inside the 640 x 480 active area.
3. Receive one packed 32-bit MMU video response per fetch, covering 28
  output positions before colour decoding. With the agreed external
  memory layout, this is one video access, not two.
4. Use two 20-word raw source-line banks; replay each for two VGA rows.
5. Use request/response handshakes, not unqualified CPU-edge data sampling.
6. Use HGR bit 7 for logical colour selection only, without pixel delay
  or spatial shift; retain neighbour context across bytes and words.
7. Keep sync running on underrun; never stretch a VGA line or frame.
8. Use RGB444 outputs, the LORES palette in section 6.1, and the unchanged
  artifact palette in section 7.4.

## 3. Shared PLL Clock And Enables

The integration-level PLL supplies one master `clk`. The baseline is
100.7 MHz, shared by SDRAM, the MMU, fetch control, line RAM, and every
VGA register. A 50.35 MHz master is an alternative configuration, with
the different memory-access budget documented in section 9.

| Quantity | 100.7 MHz Master | 50.35 MHz Master |
|---|---|---|
| Master period | 9.930487 ns | 19.860973 ns |
| 50.35 MHz base-rate enable | Every 2 master clocks | Every master clock |
| `pixel_ce`, effective 25.175 MHz | Every 4 master clocks | Every 2 master clocks |
| Full CPU period | 96 master clocks | 48 master clocks |
| CPU phase transition | Every 48 master clocks | Every 24 master clocks |

```text
VGA rate       = 50.35 MHz / 2  = 25.175 MHz
CPU rate       = 50.35 MHz / 48 = 1.048958333 MHz
CPU period     = 953.326713 ns
CPU half-cycle = 476.663357 ns
```

Use one shared divider to generate `pixel_ce`, `cpu_rise_ce`,
`cpu_fall_ce`, and the registered `cpu_clk` waveform. All internal
sequential logic uses `posedge clk`; VGA counters and output stages
advance only on `pixel_ce`. CPU-side logic uses the corresponding
phase enables. Do not clock internal logic from `cpu_clk` or a fabric
divide-by-two/four signal. Thus this is genuinely one internal clock
domain, not merely several related clocks declared asynchronous.

There is no dedicated VGA clock input and no asynchronous video/memory
clock crossing. If the PLL exposes both frequencies, use 100.7 MHz as
the internal master and enables for the slower rates, rather than
clocking different parts of this block from both PLL outputs.

The standalone block can own the divider, as the LCD block does. System
integration must retain one shared divider owner if CPU timing is moved
to a common parent. Do not create independent copies with uncertain
phase. Divider counters run continuously through video blanking and
line/frame boundaries. Each VGA frame contains exactly 17,500 CPU periods.

Assert reset while the PLL is unlocked and release it synchronously to
the master clock. Clock generation, lock detection, and board-level
clock routing remain outside the block.

The SDRAM interface now drives two parallel W9825G6KH x16 chips with
32-bit DQ, four DQM signals and burst length 1. Pass `CLOCK_HZ` as
`100_700_000` or `50_350_000`, matching the actual master. Defaults are
`SPEED_GRADE=6` and `CAS_LATENCY=2`, supported at 100.7 MHz by the confirmed
-6 parts. Board timing closure and PLL/SDRAM pin constraints still require
verification; see the [SDRAM timing reference](../sdram/README.md).

## 4. VGA Timing And Image Geometry

### 4.1 Standard Raster

Counters run continuously: `h = 0..799`, `v = 0..524`.

| Interval | Horizontal Pixels | Vertical Lines |
|---|---:|---:|
| Active video | 640 | 480 |
| Front porch | 16 | 10 |
| Negative sync pulse | 96 | 2 |
| Back porch | 48 | 33 |
| Total | 800 | 525 |

- `vga_de`: high exactly for `0 <= h < 640 && 0 <= v < 480`;
  low for all horizontal and vertical blanking. It covers all 640 pixels
  of each active line, including the Apple-image borders, regardless of RGB
  colour, fetch validity, or video mode. It is **not** limited to the
  560 x 384 Apple image window and is not a blank/black pixel detector.
- `vga_hsync_n`: active-low, low for `656 <= h < 752` on every one
  of the 525 raster lines; high for the other 704 pixel periods.
- `vga_vsync_n`: active-low, low for `490 <= v < 492`, covering two
  complete 800-pixel raster lines; high for the other 523 lines.
- RGB is black outside active video, irrespective of border colour.
- Line rate: 25,175,000 / 800 = 31,468.75 Hz.
- Frame rate: 25,175,000 / (800 x 525) = approximately 59.940476 Hz.
- Line duration: approximately 31.777557 us.

Interval ends above are exclusive. The `h` and `v` equations describe
the **undelayed** counters in `apple_vga_timing`. At the public VGA
outputs, RGB, HSYNC, VSYNC, and DE are all registered through the same
three pixel-enable stages, so they describe the *same displayed pixel*.
Capture the output pins together; do not use the live, undelayed `h_count`
or `v_count` as the framebuffer write coordinate. See section 8.3.

The complete scanline is active pixels 0..639, front porch 640..655,
HSYNC-low 656..751, and back porch 752..799. The complete frame is
active lines 0..479, front porch 480..489, VSYNC-low 490..491, and
back porch 492..524. Neither sync signal is a pixel clock. The monitor
uses RGB and negative-polarity HSYNC/VSYNC; the DE pin is an additional
**co-simulation and digital-observation aid**, not an analogue VGA
monitor requirement.

### 4.2 LCD-Compatible Image Window

| Region | Active Raster Coordinates |
|---|---|
| Left border | `h = 0..39` |
| Apple image | `h = 40..599`, `v = 48..431` |
| Right border | `h = 600..639` |
| Top border | `v = 0..47` |
| Bottom border | `v = 432..479` |

Within the Apple window:

```text
apple_x          = h - 40                         // 0..559
apple_line       = (v - 48) >> 1                  // 0..191
source_word      = apple_x / 28                   // 0..19
position_in_word = apple_x % 28                   // 0..27
hgr_source_x     = apple_x >> 1                   // 0..279 
```

Source line `line` appears on physical lines `48 + 2*line` and
`49 + 2*line`. These are output coordinates, not memory addresses.
Fetch coordinates may describe a prefetched future line rather than
the line currently being displayed.

Default active-area border colour is black, selected by a 12-bit
`BORDER_RGB` parameter. There is no LCD black/white polarity inversion.

### 4.3 Pixel-Accurate External Observation Contract

The pins change only on a `pixel_ce` event, at 25.175 MHz effective
pixel rate (four master clocks at 100.7 MHz, or two at 50.35 MHz). They
hold their registered values on all intervening master clocks, including
when adjacent pixels have identical RGB values. DE also remains high
across all 640 pixels, so **DE/sync edges alone cannot supply a sampling
clock**. A co-simulation consumer must obtain exactly one *output-pixel
sample* per pixel-enable event, after the registered outputs settle.
Both public controllers expose `vga_pixel_ce`, registered from the internal
`pixel_ce` on the same master edge as the RGB/sync/DE update. After each
rising-edge `eval()`, a consumer checks this strobe and captures the settled
pins when high. The strobe lasts one master cycle, is low during reset,
and covers active video and blanking. No consumer-side divider or phase
tracking is needed. It is an observation signal, not a physical VGA monitor
pin or a generated clock.

All counts below refer to consecutive output-pixel samples, not master
clock edges:

| Output observation | Exact expected count or transition |
|---|---|
| DE high on each active line | 640 consecutive pixels, from displayed x=0 through x=639 |
| DE low after that line | 160 consecutive pixels, through x=799 |
| DE high per complete frame | 640 x 480 = 307,200 pixel samples |
| Horizontal negative sync | 96 consecutive low pixels on every raster line |
| Vertical negative sync | 1,600 consecutive low pixels (two complete lines) per frame |
| Complete line / frame | 800 pixel samples / 800 x 525 = 420,000 pixel samples |
| Active image within DE | displayed x=40..599, y=48..431; all surrounding DE-high pixels are borders |

A rising DE edge identifies x=0 for an active output line, after the
common output-pipeline delay; increment x for each subsequent sampled
pixel while DE is high. Vertical position is the number of completed
active output lines since the frame boundary, **not** the instantaneous
value of `v_count`. HSYNC is low only when DE is low; VSYNC is low
only when DE is low. Ignore initial/partial frames until the observer
has synchronised to a complete VSYNC transition. Reset holds DE low
and both sync outputs high. No underrun, colour or soft-switch change
may modify this cadence.

## 5. Proposed External Interface

### 5.1 Ports

| Signal | Direction / Width | Contract |
|---|---|---|
| `clk` | Input, 1 | Shared PLL master, 100.7 MHz baseline or 50.35 MHz alternative |
| `reset_n` | Input, 1 | Reset source; synchronous release to `clk` after PLL lock |
| `cpu_clk` | Output, 1 | Registered 50.35 MHz / 48 phase waveform; not an internal clock |
| `cpu_rise_ce`, `cpu_fall_ce` | Output, 1 each | One-master-clock CPU phase enables from the shared divider |
| `fetch_req` | Output, 1 | Active-high request, held until response completion |
| `fetch_apple_line` | Output, 8 | Requested source line, 0..191 |
| `fetch_word` | Output, 5 | Requested packed word, 0..19 |
| `video_data` | Input, 32 | One word in the existing LCD packed format below |
| `video_data_valid` | Input, 1 | Active-high completion pulse for the held request |
| `dhires_enable` | Input, 1 | Response width metadata: 0 selects 280 pixels/40 columns, 1 selects 560 pixels/80 columns; constant throughout a source-line fill |
| `color_enable` | Input, 1 | Response colour metadata: 0 selects monochrome, 1 selects HGR/DHGR artifact colour; ignored by native LORES; constant throughout a source-line fill |
| `SW_TEXT`, `SW_HIRES` | Input, 1 each | Both low select native LORES; any other combination selects the original pixel-bit path |
| `SW_MIXED` | Input, 1 | Force effective HIRES low and TEXT high on displayed Apple lines 160..191; select monochrome glyph pixels there |
| `vga_r`, `vga_g`, `vga_b` | Output, 4 each | Registered RGB444, updated only on `pixel_ce` |
| `vga_hsync_n`, `vga_vsync_n` | Output, 1 each | Registered, negative-polarity pulses: H low for x=656..751 on every line; V low for y=490..491 |
| `vga_de` | Output, 1 | Registered high for all x=0..639 of every y=0..479 line (including borders); low on all porches and sync intervals; aligned with RGB |
| `vga_pixel_ce` | Output, 1 | Registered one-master-cycle strobe marking settled RGB/sync/DE updates, including blanking; low during reset |
| `video_underrun` | Output, 1 | Sticky missing-line indication in the master domain |
| `fetch_error` | Output, 1 | Sticky response/protocol error in the master domain |

The board wrapper connects the four bits per channel to its DAC and pins;
electrical
VGA drive circuitry is external. All control, data, and diagnostics use
the same master domain. There is no `fetch_lower`, because VGA is not dual-scan.

### 5.2 Fetch Protocol

All fetch/data signals are synchronous to `clk`; handshakes can proceed
on every master edge, not just when `pixel_ce` is asserted.

1. Assert request and present line and word. Hold them unchanged until
  the response completes.
2. The provider captures each held request once and may delay its response
  while fetching the data. There is no separate acceptance signal.
3. Return one master-clock `video_data_valid` pulse, with data and mode.
  Complete on a rising edge with `fetch_req && video_data_valid` high,
  then deassert request for at least one master clock.
4. Capture the reserved bank/word slot. Advance the word counter only on
  response completion.
5. Issue words 0..19 in order. Publish a bank only after all 20 responses
   and their metadata have been stored.

Only one logical word is outstanding. Issuing a request reserves storage,
so no response backpressure is necessary. The earliest completion is the
first rising edge with request high; no separate acceptance cycle is
required. Unsolicited/duplicate responses and mode changes during a line
set `fetch_error`; an invalid fill is not published.

Latch `dhires_enable` and `color_enable` with word 0 and compare each
with subsequent words. Either changing invalidates the fill. The external
renderer selects the enables using the requested source line, allowing
graphics followed by externally rendered monochrome text. Both displayed
copies use the same line-latched enables.

## 6. Packed Input And Modes

Use the existing [LCD input contract](../lcd_controller/README.md) and
[LCD unpacker](../lcd_controller/lcd_pixel_unpack.v) as the authoritative
payload definition. Preserve their layout exactly; the word is not four
ordinary pixels:

```text
video_data[31:0] = {MAIN+1[7:0], AUX+1[7:0], MAIN[7:0], AUX[7:0]}
```

The following pixel-bit interpretations apply when either effective `SW_TEXT`
or `SW_HIRES` is high. LORES retains the byte layout but uses complete
eight-bit colour bytes, as specified in section 6.1.

| Word Bits | Byte | Pixel Order | HGR Use |
|---|---|---|---|
| `7:0` | AUX | Bits `0..6`, LSB first | Ignored |
| `15:8` | MAIN | Bits `8..14`, LSB first | Bit 15 selects this byte's HGR colour pair |
| `23:16` | AUX + 1 | Bits `16..22`, LSB first | Ignored |
| `31:24` | MAIN + 1 | Bits `24..30`, LSB first | Bit 31 selects this byte's HGR colour pair |

Unlike the LCD, HGR must retain bits 15 and 31 for colour reconstruction.
This uses existing byte bits, not extra fields or a new packing scheme.
The provider must preserve the original MAIN bit 7 in HGR mode even
though the LCD itself ignores it. The low seven-bit fields remain
already rendered pixel bits, as required by the LCD contract.

| `dhires_enable` | `color_enable` | Name | Source Interpretation |
|---|---|---|---|
| `0` | `0` | `MONO_280` | MAIN then MAIN+1; duplicate every individual bit horizontally |
| `0` | `1` | `HGR_280` | Same 14 native bits, with each MAIN byte's bit-7 phase information |
| `1` | `0` | `MONO_560` | AUX, MAIN, AUX+1, MAIN+1; 28 individual bits |
| `1` | `1` | `DHGR_560` | Same 28-bit serial stream, decoded into artifact colour |

On this legacy path, all byte high bits are ignored in both 560 modes.
AUX is ignored in both 280 modes. Monochrome 1 is white and 0 is black. Each 280-mode word has
14 native pixels occupying 28 VGA positions; each 560-mode word has 28
native samples occupying 28 positions. Every source line needs 20 words.

### 6.1 Native LORES

The separate [LORES decoder](apple_vga_lores.v) is selected only when
the effective `SW_TEXT == 0 && SW_HIRES == 0`. These synchronous control inputs
are sampled on each pixel enable, not stored with fetched data.
`dhires_enable` still supplies the line-latched width. `color_enable`
is ignored by the LORES decoder, but both response enables must still
agree within a source-line fill.

Each colour byte is `{lower_block_colour[3:0], upper_block_colour[3:0]}`.
Use bits `3:0` when displayed `apple_line[2]` is zero and bits `7:4` when
it is one. Thus each character row contains two four-source-row blocks,
each eight VGA rows high. Use the displayed line, not the prefetched line.

- 40 columns: positions 0..13 use MAIN and 14..27 use MAIN+1. AUX bytes
  are ignored. Each block occupies 14 x 8 VGA pixels.
- 80 columns: positions 0..6 use AUX, 7..13 MAIN, 14..20 AUX+1, and
  21..27 MAIN+1. All 32 packed bits are used. Blocks are 7 x 8 VGA pixels.

Both widths have 48 block rows in the existing 560 x 384 image. The
provider supplies raw LORES bytes using external LORES memory addressing;
fetch coordinates, bandwidth, line buffering, and black-on-underrun
behavior remain unchanged.

LORES uses the following independent palette. Each hex digit is already
a four-bit output channel; no further scaling is applied.

| Colour Nibble | RGB444 |
|---|---|
| `0` | `000` |
| `1` | `805` |
| `2` | `30D` |
| `3` | `C1F` |
| `4` | `061` |
| `5` | `777` |
| `6` | `18F` |
| `7` | `A9F` |
| `8` | `440` |
| `9` | `E50` |
| `A` | `BBB` |
| `B` | `F7D` |
| `C` | `1C0` |
| `D` | `CC1` |
| `E` | `4F8` |
| `F` | `FFF` |

## 7. Apple IIe Colour Reconstruction

### 7.1 Fidelity Target

Implement phase-aware digital reconstruction of Apple IIe artifact colours.
VGA carries RGB, not an NTSC composite waveform. The logical 560-sample
Apple line defines colour phase; the 25.175 MHz pixel enable only places
those reconstructed samples on the monitor.

The baseline is documented HGR six-colour and DHGR 16-colour behaviour,
with continuous byte/word context. Analogue TV bandwidth, dot crawl, RF
noise, PAL, and monitor-specific composite filtering are not simulated.
Exact analogue fringe colours are not promised by this palette-based
first implementation.

### 7.2 HGR: 280 Native Pixels

Decode MAIN bits 0..6, then MAIN+1 bits 0..6. Native column parity belongs
to the full line, not the bit position within a seven-pixel byte.

The analogue Apple IIe uses MAIN bit 7 as a half-dot phase control.
For this RGB VGA implementation it is only a logical colour-pair select.
Do not delay the pixel stream, shift a byte or pixel spatially, insert
a pixel, or change any clock/enable timing when bit 7 changes. This
explicitly chooses canonical digital HGR colours rather than reproducing
the analogue half-dot displacement or its transition fringes.

| Required Pattern | Byte Bit 7 = 0 | Byte Bit 7 = 1 |
|---|---|---|
| Isolated lit pixel, even native column | Purple | Medium blue |
| Isolated lit pixel, odd native column | Light green | Orange |
| Lit native pixel with a lit neighbour | White | White |
| All zero bits | Black | Black |

The complete digital decoding rule, in priority order, uses the five-bit
neighbour window (`prev2, prev, current, next, next2`):

```text
if current_bit == 1:
  if previous_bit || next_bit:
    palette_index = 0xF
  else:
    palette_index = [0x3, 0xC, 0x6, 0x9][(main_bit7 << 1) | native_column[0]]
else if previous_bit && next_bit && !(prev2_bit && next2_bit):
  palette_index = [0x3, 0xC, 0x6, 0x9][(main_bit7 << 1) | !native_column[0]]
else:
  palette_index = 0x0
```

Unlit pixels sandwiched between lit pixels where at least one neighbour is
an isolated colour dot (i.e. not a `1 1 0 1 1` one-pixel black gap between
white strokes) fill with the surrounding artifact colour so solid colour
runs (`1 0 1 0 ...`) render continuously instead of striping. Isolated lit
pixels (`0 1 0`) do not smear into adjacent unlit pixels.

The current byte supplies `main_bit7`, never the previous byte. Neighbour
bits (`x-2..x+2`) cross byte and packed-word boundaries; do not break a
white or colour run at each seven-bit or 14-bit group. Pad neighbours beyond
source-line edges with zero. Every decoded native colour occupies exactly two
consecutive VGA positions. Both doubled rows replay the same sequence.

Test all 32 combinations and the cross-byte/word cases against these
rules. Independent analogue captures are not an acceptance requirement
for this explicitly digital colour model. The shared output pipeline
still has its fixed latency, identical for both bit-7 values.

### 7.3 DHGR: 560 Serial Samples

Form a continuous `b[x]`, `x = 0..559`, by concatenating the low seven
bits of AUX, MAIN, AUX+1, MAIN+1, LSB first. No pixel duplication or
HGR-style phase flag applies.

Use a four-sample sliding window and line-relative phase:

```text
window(x) = {b[x], b[x+1], b[x+2], b[x+3]}
phase(x)  = x mod 4
pattern   = rotate_right_4(window(x), phase(x))
```

The leftmost displayed sample occupies window bit 3. The rotation
normalises a repeating carrier to its line-start orientation. Pad
samples beyond column 559 with black. Phase starts at Apple column zero,
not at a VGA sync edge, porch boundary, or alternating frame phase.

The reference's DHGR pattern code is not numerically the ordinary lores
palette index. For `pattern = p[3:0]`, use:

```text
palette_index = {p[1], p[2], p[3], p[0]}
```

Repeating serial `0001` is deep red, `0010` is brown, `1000` is dark
blue, and `1100` is medium blue. Directly indexing the lores palette
with the raw pattern would exchange several colours.

The window crosses seven-bit byte boundaries. Each byte advances phase
by seven samples, three modulo four. Never restart phase at each byte.
A 28-sample word ends on the same modulo-four phase but must not clear
lookahead at its boundary.

Use Table 4-16's solid-fill bytes as mandatory bit-order tests. For
AUX/MAIN/AUX+1/MAIN+1, `08/11/22/44` must produce deep red and
`11/22/44/08` dark blue away from the line edge. Monochrome bypass
must still expose the original 560 separate samples.

### 7.4 Fixed RGB444 Palette

Both decoders emit a four-bit index into one 16 x 12-bit RGB ROM, not
an IIgs palette RAM. Freeze the following RGB444 values for this revision.
They are the previous draft's hue choices quantised to the upper four
bits of each channel, not a claim of analogue Apple voltage calibration.
No additional monitor-profile decision is needed before implementation.

```text
rgb[11:0] = {vga_r[3:0], vga_g[3:0], vga_b[3:0]}
BORDER_RGB = 12'h000
```

| Index | Colour | RGB444 Hex |
|---|---|---|
| 0 | Black | `000` |
| 1 | Deep red / magenta | `906` |
| 2 | Dark blue | `22E` |
| 3 | Purple | `C3F` |
| 4 | Dark green | `080` |
| 5 | Gray 1 | `888` |
| 6 | Medium blue | `09F` |
| 7 | Light blue | `AAF` |
| 8 | Brown | `640` |
| 9 | Orange | `F50` |
| A | Gray 2 | `888` |
| B | Pink | `F8E` |
| C | Light green | `1D0` |
| D | Yellow | `DD0` |
| E | Aquamarine | `7FD` |
| F | White | `FFF` |

Identical RGB for both gray codes is intentional for this composite-style
profile. Monochrome text bypasses artifact decoding.

## 8. Buffers, Prefetch, And Synchronous Ownership

### 8.1 Two Source-Line Banks

Store raw words, including their phase flags:

```text
2 banks x 20 words x 32 bits = 1,280 bits = 160 bytes
```

Each bank also holds source-line, frame-generation, mode, valid, and
error metadata. Use simple dual-port RAM with a common master clock:
fetch control writes, display prefetch reads. Never write a bank reserved
for display. Read enables hide RAM latency without creating another clock.

These banks replace the LCD's upper/lower 56-bit pair buffers. Complete
line storage supports vertical replay without fetching the line again.

```text
FREE -> FILLING -> READY -> DISPLAY_FIRST -> DISPLAY_SECOND -> FREE
```

Prefetch lines 0 and 1 before the Apple image begins. After the second
displayed row ends, refill that bank for `old_line + 2`, if it exists.
The other bank covers the intervening source line. Pixel data and mode
are snapshots of the completed fill, not live memory changes during replay.

There are two physical scan lines between bank release and its next use.
Target publication at least one physical line before use, reserving the
other for timing margin. Fetch 3,840 logical words per frame, not 7,680.

### 8.2 Single-Clock Ownership Protocol

One bank controller owns the registered bank states, tags, and word
counts. Fetch and display control send it synchronous events; they do
not independently drive the same state registers.

1. Display control releases a bank after the second row and identifies
  the next required source line/frame tag.
2. Fetch control claims the free bank and stores responses in order.
3. The twentieth response writes the final word and registers the bank
  as ready with its final metadata. Other sequential logic observes
  that readiness on a subsequent master edge, not before the write.
4. Display control selects a matching ready bank before the first row;
  contents and mode remain unchanged across both displayed copies.
5. A bank cannot be filled again until display releases it. Late fills
  must drain before their storage or frame tag is reused.

No asynchronous FIFO, CDC toggle mailbox, or data-bus synchronisers are
needed between these modules. Ordinary synchronous ownership rules and
RAM read-during-write exclusion still apply. Reset clears the common
controller and invalidates both banks.

### 8.3 Pixel Lookahead And Output Pipeline

Preload current/next words before Apple column zero, using the left
border as synchronous-RAM read headroom. Keep previous-bit context and
current-byte colour metadata in registers. Read ahead for HGR neighbours and DHGR's three
future samples before crossing a packed-word boundary.

Twenty RAM reads per displayed row are sufficient. Each word lasts 28
pixel enables, or 112 baseline master clocks, comfortably hiding a
one-master-cycle RAM read. A 560-entry RGB
framebuffer or combinational memory is unnecessary.

Plan three registered stages: window/phase capture, colour-index decode,
then palette/RGB output. Delay HSYNC, VSYNC, DE, border selection, and
image-valid by the same three pixel-enable events, 12 master clocks at
100.7 MHz or six at 50.35 MHz. All these stages use `posedge clk` with
`pixel_ce`; RGB and sync remain stable between enables. RAM prefetch is
ahead of this pipeline. If its depth changes, update one shared latency
definition and the timing tests, not individual sync offsets.

LORES captures its decoded RGB and enable in stage 1, copies both in
stage 2, and selects LORES or the original palette at the existing final
RGB register. It adds no pixel latency or changes to sync/DE alignment.

## 9. Bandwidth And MMU Integration

### 9.1 Consumption And Refill Budget

```text
28 VGA pixels / 25.175 MHz = 1.112214499 us
one logical word / 953.326713 ns supplies 29.370833 million positions/s
required active scanout rate = 25.175 million positions/s
per-word time margin = 158.887786 ns
20 words x 953.326713 ns = 19.066534 us nominal source-line fill time
one VGA scan line = 31.777557 us
```

In baseline master clocks, one CPU period is 96 and 28 VGA positions
take 112. Therefore six words consume exactly seven CPU periods: the
supply rate has 7/6 of the required active-scanout bandwidth. The fetch
scheduler idles according to bank demand, not a fixed seventh-cycle rule.

At the earlier rounded CPU period of 960 ns, VGA consumes
`25.175 MHz x 960 ns = 24.168` pixel periods, approximately 24, not 28.
With the actual PLL-derived CPU period, the consumption is exactly
`96 / 4 = 48 / 2 = 24` pixel periods per CPU cycle. One packed video
read supplies 28 positions, four more than the 24 consumed, giving
16.666667 percent bandwidth headroom. Blanking and the image borders
reduce demand further; this comparison already covers active scanout.

One assembled word per CPU period is sufficient during active scanout.
Prefetch and vertical replay reduce real memory demand further. A
nominal fill fits in one scan line with approximately 12.711023 us left
for synchronous handoffs, refresh, and arbitration jitter before the
one-line-ahead publication target. This is a budget, not measured WCET.

### 9.2 One Video Access And One CPU Access

One MMU video read returns the complete packed 32-bit word. In 560 mode
its four seven-bit fields supply 28 source samples; in 280 mode its 14
MAIN samples are doubled into 28 output positions. This depends on the
LCD packed-word layout fixed in section 6; address translation stays external.
The SDRAM controller reads both x16 chips simultaneously in one 32-bit
transfer (burst length 1).

The required schedule is therefore one video read plus one CPU access
per CPU cycle, with a cache miss as the CPU read worst case. Existing
MMU/cache latency, recalculated for the new PLL frequencies, CAS latency
2, grade-6 timing and the default timing guard, gives:

| Operation | 100.7 MHz MMU | 50.35 MHz MMU |
|---|---:|---:|
| Core read | 13 clocks = 129.096 ns | 11 clocks = 218.471 ns |
| Core byte write | 12 clocks = 119.166 ns | 9 clocks = 178.749 ns |
| CPU read cache miss | 17 clocks = 168.818 ns | 15 clocks = 297.915 ns |
| CPU byte write | 15 clocks = 148.957 ns | 12 clocks = 238.332 ns |
| Video read | 15 clocks = 148.957 ns | 13 clocks = 258.193 ns |
| Available per CPU or video half-phase | 48 clocks = 476.663 ns | 24 clocks = 476.663 ns |

Core figures are measured without refresh stalls; MMU figures add the
registered handoff stages. The grade-6 profile uses an 18 ns tRCD/tRP
minimum, giving three clocks at 100.7 MHz and two at 50.35 MHz, including
the default guard clock. Queueing and refresh can extend these latencies.

Both operations fit their own half-phase at either master frequency:
at 100.7 MHz the CPU miss/video paths need 17/15 of the available 48
clocks; at 50.35 MHz they need 15/13 of the available 24 clocks. A
following synchronous consumer observes each registered response on
another master edge, which also fits these no-refresh budgets. The
operations occupy their assigned half-phases; summing their latencies
is not the elapsed duration of the fixed-phase schedule.

The [current MMU](../sdram/sdram_mmu_bridge.v) already implements this
schedule: `cpu_phase = 0` issues one video read, and `cpu_phase = 1`
issues one CPU access. No second video slot, extra CPU clock edge,
changed arbitration policy, or SDRAM/MMU RTL change is needed for this
bandwidth requirement.

A synchronous integration adapter still connects the VGA fetch handshake
to that existing phase interface. It holds a pending request, supplies
the externally translated `video_addr` before the video phase is sampled,
and forwards the matching `video_rdata`/`video_rdata_valid` as one response.
Do not wire `fetch_req` to `cpu_phase`; the CPU waveform continues to
define the phases. Honour the existing `phase_ready` contract and check
`phase_overrun` during refresh-inclusive integration tests.

The MMU performs a mandatory video read on every video phase even if
the VGA has no pending fetch. The adapter discards those unused results;
they must not appear as unsolicited VGA responses or advance its word
counter. VGA bank demand can idle independently of those MMU reads.

Require one complete logical word per 953.326713 ns while servicing a line,
from one video phase per CPU cycle. Account separately for bounded
refresh/arbitration stalls and adapter startup. Validate half-phase
readiness and complete-bank publication deadlines with actual refresh
enabled, especially in the tighter 50.35 MHz configuration. These
no-refresh calculations establish bandwidth, not a verified bound for
every refresh alignment.

Fetch demand is work-conserving: fill a free bank when it needs words,
and idle when both banks are ready or no future source line needs filling.

## 10. Reset, Underrun, And Recovery

- Reset invalidates banks, clears outstanding/word counters, decoder
  history, pipeline-valid bits, and sticky diagnostics.
- Start black; after reset release, keep sync running even if memory
  never responds.
- Select only a complete bank with the expected line/frame tag. Never
  display a partial or stale bank.
- If a bank is missing when its first displayed row starts, output black
  for that entire two-row Apple line and set `video_underrun`. Do not
  splice in late data mid-row or only on the second displayed copy.
- Keep outstanding requests asserted until their late responses drain;
  there is no cancellation port. Never reuse their bank or reinterpret
  them as newer requests.
- Discard stale completed fills by tag. Resume on a correctly tagged
  complete subsequent line. If orderly recovery is impossible, drain
  outstanding work and re-prime lines 0/1 at a frame boundary.
- Image errors must not stretch HSYNC, VSYNC, DE, or the raster.

## 11. Implemented RTL Responsibilities

| Module Identifier | Responsibility |
|---|---|
| `apple_vga` | Top-level wiring, resets, interfaces, parameters |
| `apple_vga_clock_enables` | Shared PLL-master divider, pixel enable and CPU phase waveform/enables |
| `apple_vga_timing` | 800 x 525 raster, image window, source coordinates |
| `apple_vga_fetch` | Demand-driven fills and response validation |
| `apple_vga_line_buffer` | Common-clock banks and synchronous tagged ownership |
| `apple_vga_unpack` | LCD packed order, native bits, HGR colour flags and lookahead |
| `apple_vga_lores` | Native 40/80-column colour-byte decoding and separate RGB444 palette |
| `apple_vga_artifact` | Logical HGR neighbour/parity colour selection and DHGR phase window |
| `apple_vga_palette` | Fixed RGB444 palette and aligned four-bit/channel output registers |
| `apple_vga_mmu_adapter` | External-address fetch adapter and mandatory idle-result filtering |
| `video_addr_gen` | Text/LORES/HIRES pages, fixed MAIN/AUX0 addressing and glyph row |
| `video_data` | Request-latched text controls, four synchronous glyph reads, atomic packed result and graphics bypass |
| `apple_vga_memory` | Complete renderer/address/text/adapter/MMU wiring and CPU startup qualification |

Reuse LCD ordering and coordinate conventions, not its CP2 divider, CP1/S
timing, upper/lower arbitration, or fixed CPU-edge data sampling. Keep the
new block standalone; no LCD changes are required.

The [usage notes](README.md) describe the implemented interfaces and
[Phase 1 runner](tests/run_vga_tests.sh). The
[MMU fixture](tests/apple_vga_mmu_tb.sv) holds the initial MMU phase low
until SDRAM initialization and its first mandatory video read complete,
then enables normal phases on a CPU rising enable. System integration
must provide that startup qualification and keep the CPU in reset until
it is ready; initialization must not release a first access partway
through a half-phase. No runtime stretching was needed in the tested
traces. SDRAM/MMU RTL remains unchanged.

### 11.1 Complete Controller

The [complete wrapper](apple_vga_memory.v) owns that startup qualification
and exports `cpu_ready` for external CPU reset release. It exposes the
full 24-bit CPU interface, active-high `cpu_m1`, and SDRAM pins, and takes raw
`SW_TEXT`, `SW_HIRES`, `SW_MIXED`, `SW_PAGE2`, `SW_ALTCHAR`, `SW_80COL`,
`dhires_enable` and `color_enable`. For each fetched line, effective text
selects `SW_80COL` for 40/80-column width and forces the renderer's
`color_enable` low. Graphics uses `dhires_enable` for width.
Request capture, per-bank metadata, and the artifact pipeline carry the
selected width and colour enable separately.

The address generator's output is already physically interleaved as
`{7'b0000000, apple_byte_address[15:0], 1'b0}`. This preserves
the AUX/MAIN packed-word format and bypasses the CPU address shuffle.
CPU logical addresses are translated only by the bridge:
only the first 128 KiB is MAIN/AUX0-interleaved. AUX1–AUX15 occupy
linear 64 KiB banks at 0x020000..0x10FFFF; higher backing addresses remain
linear. CPU bank selection belongs to the external Apple MMU.
For reads, sampled `cpu_m1=1` selects the instruction cache and `0` the data
cache. The bridge instantiates two `direct_mapped_cache` modules with independent
storage. Writes always use data and invalidate the corresponding physical index
in both caches before one SDRAM write. `CACHE_INDEX_BITS` sizes each cache.

The text stage snapshots controls and glyph row at the initial held
request, accepts its memory response once, and issues four consecutive
synchronous ROM reads in AUX/MAIN/AUX+1/MAIN+1 order. Its final drain
commits the complete result and one-cycle valid pulse five master-clock
periods after data acceptance. Non-text data bypasses unchanged on the
acceptance edge. The adapter remembers each request until it goes low,
preventing a second SDRAM fetch during glyph conversion. Reset cancels
all pending ownership and conversions. Neither stage changes pixel/sync
pipeline latency or creates another clock domain.

The fetcher snapshots the raw switches before requesting the first word of
each source line. TEXT wins over HIRES; MIXED also selects text on source
lines 160..191. Otherwise HIRES selects the graphics page, or LORES uses
the text page. The wrapper uses the captured controls and `fetch_apple_line`
for addresses, glyph conversion, and mode metadata, without changing
CPU-visible latches. `dhires_enable=0` and `SW_80COL=1` allow 280-pixel
graphics followed by 80-column text; the opposite settings allow 560-pixel
graphics followed by 40-column text. Each line bank retains its selected
mode and width, so prefetching line 160 does not change earlier rows.
The timing mapping is `apple_line=(v_count-48)/2` inside the image, so the
mixed text band covers VGA rows 368..431, with two VGA rows per source line.

The wrapper generates the flash state internally by counting falling edges
of the registered VGA VSYNC in the master domain. It toggles every 15 frames,
dividing the approximately 60 Hz raster by 30 for a full flash cycle at
approximately 2 Hz. Reset clears the divider and state; the text stage
snapshots the flash state with each request. It is never a sequential clock.

All mode inputs must be synchronous to `clk`. Keep controls stable for each
request and response enables consistent across each source-line fill. Parameters,
port usage, and the request-release contract are in the
[usage notes](README.md#complete-video-and-memory-controller).

The [complete-controller fixture](tests/apple_vga_memory_tb.sv) exercises
the real SDRAM pin model at both master clocks, with independent video
address, glyph, packed replay, CPU interleave, and raster scoreboards.
It extends Phase 1 implementation evidence without closing FPGA ROM/RAM
inference, board timing, or deferred Phase 2 visual gates.

### 11.2 Future Objective: VGA Signal-to-SDL Co-simulation Adapter

Implement a **host-side observation/interface layer** that connects the
Verilated `apple_vga` or `apple_vga_memory` output pins to a
640 x 480 SDL framebuffer/texture. The C++ RGB444 observer now retains
complete frames using `vga_pixel_ce`; SDL conversion and presentation remain
the **next integration objective**. The existing `co-simulation/sdl_library/`
contains SDL host components that
may be reused; the new adapter must use this controller's
`vga_*_n` negative-polarity sync contract rather than assuming the
older `rtl_dev` signal naming or timing.

**Input observation:** sample `vga_r[3:0]`, `vga_g[3:0]`,
`vga_b[3:0]`, `vga_de`, `vga_hsync_n`, and `vga_vsync_n`
together, exactly once per output-pixel enable, **after** the output
register update (see 4.3). Use the public registered `vga_pixel_ce`
after each master-clock rising-edge `eval()`. Do not call the pixel writer
once per master clock, infer samples from RGB changes, or sample on
DE/HSYNC/VSYNC edges alone.
The FPGA top-level need not route DE to a physical VGA monitor.

**Buffer mapping and presentation:**

1. Maintain a host-owned, pitch-aware 640 x 480 RGB888/ARGB8888
   framebuffer, or an equivalent SDL streaming texture. Convert each
   RGB444 nibble to eight bits by `channel8 = channel4 * 17`.
   The full DE-high active area is captured, including both borders.
2. On each output-pixel sample with DE high, write the next x position
   of the current active line; the first DE-high sample after horizontal
   blanking is x=0 and the last is x=639. Advance y after exactly 640
   pixels, and accept exactly 480 active rows per completed frame.
   Blanking and sync samples **never** write to the image buffer.
3. Recognise falling/rising edges of the *active-low* HSYNC and VSYNC
   at pixel-sample granularity. Use VSYNC to re-synchronise/mark a new
   frame and validate horizontal timing using HSYNC. Present/swap a
   fully captured framebuffer to SDL at one frame boundary, not on
   every pixel; discard initial partial frames after reset.
4. Keep the observation layer separate from the RTL memory, fetch,
   colour decoder, and CPU scheduling. SDL event processing/presentation
   must not stretch simulation clocks, VGA timing, or SDRAM arbitration.
   The public `vga_pixel_ce` observation strobe must not become a generated
   clock or change synthesised VGA timing.

**Acceptance criteria for the future adapter:** demonstrate correct
640 x 480 indexing without dropped/repeated pixels for both master-clock
profiles; 800 samples per line, 525 lines per frame, 640 DE-high samples
for each of 480 lines, 96 HSYNC-low samples per line, two VSYNC-low
lines, matching RGB444-to-SDL colours, image placement at x=40..599 /
y=48..431, stable operation on black/constant-colour images, and
clean resynchronisation after reset. Test the actual public pins,
including their existing three-stage common latency, not only raw
internal raster counters. The current RTL unit test already checks
the raw timing model against all registered output-pin values; SDL
framebuffer capture and presentation remain to be implemented.

## 12. Verification And Implementation Gates

### Phase Assignment

The numbered checks below retain their existing order and have the
following agreed acceptance phases:

| Check Group | Phase 1: Implementation Verification | Phase 2: Post-Integration Verification |
|---|---|---|
| Raster And Packing | Items 1, 2, 3, 5, and 6 | Item 4 |
| Colour | None | All items |
| Fetch, Enables, And Integration | All items | None |

Phase 1 is the implementation verification and acceptance gate. It
includes all listed fetch/MMU integration checks in the implementation
test harness, plus the assigned raster and packing checks.

Phase 2 is explicitly deferred during RTL implementation and Phase 1
verification. It runs after system integration and covers image placement,
margins, visible pipeline alignment, doubled-row appearance, and all
colour checks. Phase 2 checks must not block Phase 1 acceptance or be
reported as passed merely because Phase 1 passes.

This defers verification, not the specified RGB444, HGR/DHGR, or image
geometry behaviour. Implement those requirements as designed. Report
Phase 1 results separately from the deferred Phase 2 checklist; any
unavailable Phase 1 gate must be reported as blocked or unverified, not
silently moved to Phase 2.

### Raster And Packing

1. Verify `pixel_ce` every four master clocks and CPU phase changes every
   48 clocks at 100.7 MHz; check the divide-by-two equivalents at 50.35 MHz.
2. Ensure all non-clock-output RTL uses only `posedge clk`, RGB/sync hold
   between pixel enables, and a complete frame spans 17,500 CPU periods.
3. Count 800 samples per line, 525 lines per frame, exactly 640 consecutive
   DE-high pixels at x=0..639 on each of 480 active lines (307,200 per
   frame), exactly 160 DE-low pixels after each active line, 96 HSYNC-low
   pixels on each line, and two full VSYNC-low lines, both negative.
   Count output-pixel-enable events, not master edges; verify the
   registered RGB/HSYNC/VSYNC/DE pipeline stays aligned.
4. Check image corners (40,48), (599,48), (40,431), (599,431), all margins,
   pipeline alignment, and identical doubled rows.
5. Verify 20 words per source line and source lines 0..191.
6. Walking-one tests across all four seven-bit fields must prove byte
   order and bit-0-leftmost ordering. Double individual MAIN bits in 280
   mode, not complete seven-bit groups.

### Colour

1. Verify HGR purple/green and blue/orange at both native parities,
   black/white, adjacent bits, and periodic colour patterns.
2. Toggle only MAIN bit 7 and check hue family with no spatial shift,
   inserted sample, or enable-timing change. AUX bit 7 must not affect HGR.
3. Exercise byte/word boundaries with differing colour flags, including
   MAIN-to-MAIN+1 and MAIN+1-to-next-MAIN transitions.
4. Exhaust all 32 HGR neighbour/parity/bit-7 combinations using the
   section 7.2 decision rules, and verify exactly two VGA positions per
   decoded native colour at every byte and word boundary.
5. Check every fixed RGB444 entry, four-bit output widths, black `000`,
   white `FFF`, and the 12-bit border parameter.
6. Check all 16 DHGR Table 4-16 solid fills, the nonidentity palette
   mapping, and all four window phases. Byte bit 7 must have no effect.
7. Repartition the same test bitstream into different chunks: output
   must remain identical across internal word boundaries.
8. Test line-edge black padding, no previous-line colour contamination,
   and monochrome bypass. Render diagnostic frames for visual review,
   identifying the palette profile and reconstruction model used.

### Fetch, Enables, And Integration

1. Randomise provider capture/response delays relative to pixel and CPU
  enables within the same master domain; no asynchronous clock phases
  are needed. Check completion on the first edge with request high.
2. Assert request stability under backpressure, one outstanding word,
   exact response accounting, bank ownership, and stable metadata.
3. Fetch each unique source line once and replay it twice.
4. Exercise reset in flight, stale tags, duplicate/unsolicited responses,
   changing modes, late fills, and startup.
5. Verify whole-line black underrun output without stretched sync,
   partial rows, unsafe writes, or late-response reassignment.
6. Verify one accepted VGA fetch consumes one 32-bit MMU video result,
   expands to 28 positions, and requires no second video access. Discard
   mandatory MMU video results when no VGA request is pending.
7. Use the existing one-video/one-CPU phase schedule with a CPU cache miss
   per 953.326713 ns, at both master frequencies. Exercise actual refresh
   and adversarial alignment to CPU/pixel enables. Recheck the new-frequency
   FSM counts, `phase_ready`, and `phase_overrun`; measure bank-ready
   deadlines, not just average throughput.
8. Require lint, timed simulation, enable/reset review, common-clock RAM inference,
   and FPGA timing analysis before hardware-readiness claims.

## 13. References And Remaining Sign-Off

- [LCD format, fetch coordinates and margins](../lcd_controller/README.md).
- [LCD packed-pixel implementation](../lcd_controller/lcd_pixel_unpack.v).
- [Apple standard-video reference](../docs/docs_architecture/apple2-standard-video-reference.md),
  sections 6/7: HGR phase/parity and DHGR Table 4-16 patterns.
- [Earlier legacy renderer design](../docs/docs_design/apple2_video_design.md),
  section 9, for context; its IIgs interfaces do not apply here.
- [Earlier renderer notes](../docs/docs_design/apple2_video_log_2026-05-13.md):
  current-byte phase ownership bug and simplified HGR decoder limitation.
- [SDRAM/MMU clock-edge timing](../sdram/sdram_mmu_bridge_design.md), section 7,
  for the bridge overhead and current 100.7/50.35 MHz timing. Section 9
  above uses the [W9825G6KH controller](../sdram/sdram_block.v) with
  32-bit single transfers and CAS 2.

The three previously open design decisions are resolved for this revision:

1. HGR bit 7 selects colours through the complete logical rule in section
  7.2. No half-dot delay, spatial shift, or analogue reference-vector/LUT
  selection gate remains.
2. RGB output is four bits per channel, with the fixed RGB444 palette
  and 12-bit border in section 7.4.
3. Input bytes, bit order, and 280/560 expansion follow the existing LCD
  contract in section 6; no new packed-word format needs designing.

This closes the design-definition gates and is sufficient to begin RTL.
It does not constitute implementation, integration, or hardware sign-off.
Implementation acceptance uses only the Phase 1 checks assigned in
section 12: Raster And Packing items 1, 2, 3, 5, and 6, and every Fetch,
Enables, And Integration item. Raster And Packing item 4 and all Colour
items belong to Phase 2 after integration; they are explicitly deferred
during implementation and Phase 1, not additional implementation gates.
Full display acceptance requires Phase 2 to pass separately. Analogue
NTSC waveform fidelity remains outside the agreed digital VGA scope.

Current results are recorded in the [verification report](verification_report.md).
Passing simulation does not close the unavailable RAM-inference or FPGA
timing checks in Phase 1, and does not claim Phase 2 acceptance.
