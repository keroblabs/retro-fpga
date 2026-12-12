# Apple II / IIGS Video Generator — RTL Design Document

**Target file:** `rtl/apple2_video.v`
**Companion module:** `apple2_memory` (see
[apple2_memory_design.md](apple2_memory_design.md))
**RTL sources:**
- `rtl/char_rom.v` (character ROM sub-module)
- `rtl/charmap.hex` (character glyph hex image)
**Archive baseline:** [rtl_archive/charmap_space.v](../../rtl_archive/charmap_space.v)

This document describes the RTL implementation of the FPGA **video
generator** that sits next to the memory controller. The memory
controller is the sole producer of pixel-data words; the video generator
is the sole consumer of those words and the sole driver of the VGA
output. Apart from the pixel stream, the video generator also *snoops*
CPU writes to keep its own copies of the IIGS Scan-Line Control Bytes
(SCB) and palette RAM, so the memory controller never has to DMA them.

---

## 1. Overview

The video generator drives a **640 × 480 @ 60 Hz** VGA output (pixel
clock 25.175 MHz = `clk ÷ 4`) from three data sources:

1. **Pixel FIFO** — 32-bit words arriving on `video_data_out` /
   `video_data_valid` from `apple2_memory`. One word contains one
   dot-octet in DHIRES layout (`{MAIN+1, AUX+1, MAIN+0, AUX+0}`) or four
   consecutive bytes in SHR layout.
2. **Character ROM** — a 4 KB BRAM instantiated inside `apple2_video`
   as the `char_rom` sub-module (§8) that holds the primary + alternate
   Apple IIe character glyphs. Addressed by `video_char_line[2:0]` (row
   within the 8-line cell) plus the latched character byte plus the flash
   clock and `SW_ALTCHAR`.
3. **Local SCB + palette BRAM** — 200 B of SCB and 16 × 16 × 12 bits of
   palette RAM, maintained by a **write-snoop** unit that taps the CPU
   bus every cycle.

The module is organised into cooperating sub-modules (§4) so each
concern (timing, FIFO, rendering per mode, colour lookup) can be
simulated and lint-cleaned in isolation.

---

## 2. Goals

- **Zero CPU-visible memory** — the generator is a pure slave of the
  memory controller plus a passive observer of the CPU bus.
- **Accurate timing** — VGA 640×480@60 Hz (industry-standard CVT
  parameters), line-doubled vertically so 200 Apple lines fill 400 VGA
  lines with 40 top + 40 bottom black border lines.
- **All five legacy modes** — 40-column TEXT, 80-column TEXT, LORES,
  HIRES, DHIRES, plus MIXED overlay.
- **IIGS Super Hi-Res** — both 320 and 640 modes, Color-Fill, per-line
  palette switching via SCB, and scan-line interrupt generation.
- **Low SDRAM pressure** — SCB/palette never cost a DMA read (they live
  in local BRAM refilled by the CPU-write snoop).
- **Single-line FIFO strategy** — one Apple-line's worth of pixel data
  (~160 B) is prefetched during the first VGA repetition line and
  replayed for the second (§8 of memory design doc).

---

## 3. Port Contract

```verilog
module apple2_video (
    input  wire        clk,              // 100.7 MHz system clock
    input  wire        reset_n,

    // -------- CPU bus snoop (write-only, passive) --------
    input  wire [23:0] cpu_addr,         // post-translation physical addr
    input  wire [7:0]  cpu_din,
    input  wire        cpu_rw,           // 1=read, 0=write
    input  wire        cpu_write_stb,    // one-clk pulse: write committed

    // -------- Pixel FIFO from memory controller --------
    input  wire [31:0] video_data_in,    // = apple2_memory.video_data_out
    input  wire        video_data_valid, // rising-edge latch
    output wire        video_data_req,   // FIFO back-pressure
    output wire [8:0]  v_scan_line,      // VGA line 0..524 (to MMU)
    output wire        v_blanking,       // active in border+blanking (to MMU)

    // -------- Tags from memory controller --------
    input  wire        SW_HIRES_in,      // post mixed-mode override
    input  wire        SW_TEXT_in,       // post mixed-mode override
    input  wire [2:0]  video_char_line,  // char-row index for TEXT/LORES

    // -------- Soft switches (from softswitch module) --------
    input  wire        SW_80COL,         // 80-column store (C018)
    input  wire        SW_80VID,         // 80-column hardware (C01F)
    input  wire        SW_ALTCHAR,       // alternate char set (C01E)
    input  wire        SW_PAGE2,         // video page 2 (C01C)
    input  wire        SW_MIXED,         // mixed mode enable (C01B)
    input  wire        SW_AN3,           // DHIRES arm (when HIRES active)
    input  wire        SW_SHR_EN,        // NEWVIDEO.7 — SHR master
    input  wire        SW_SHR_MONO,      // NEWVIDEO.5 — DHR monochrome
    input  wire        SW_MONOCOLOR,     // C021 bit 7
    input  wire [7:0]  SW_TBCOLOR,       // C022 — text fg [7:4] / bg [3:0]

    // -------- Interrupt outputs --------
    output wire        irq_vbl,          // vertical-blank IRQ
    output wire        irq_scanline,     // SHR scan-line IRQ (SCB bit 6)

    // -------- VGA output --------
    output wire [3:0]  vga_r,
    output wire [3:0]  vga_g,
    output wire [3:0]  vga_b,
    output wire        vga_hsync,
    output wire        vga_vsync,
    output wire        vga_de,           // data-enable (active pixel)

    // -------- Verification / monitoring --------
    output wire [9:0]  vc_out            // Raw VGA line counter 0..524
                                         // (== internal `vc`; `v_scan_line`
                                         //  exposes only `vc[8:0]`)
);
```

### 3.1 Clock domain

All signals are synchronous to `clk` (100.7 MHz). The pixel clock is a
**clock-enable** (`pix_ce`, asserted every 4th `clk` when VGA is in
active area) rather than a separate clock.

### 3.2 CPU snoop interface

The generator does **not** arbitrate for the CPU bus. The memory
controller already presents `cpu_addr`, `cpu_din`, `cpu_rw` combinationally
on its ports (cf. `apple2_memory` §7). The generator listens; on a
valid write (`cpu_write_stb=1 && cpu_rw=0`) whose address falls in an
SCB or palette region it latches the byte into its local BRAM. See §7.

The single-cycle pulse `cpu_write_stb` is produced by the top-level
wrapper and marks the CPU slot during which the write is committed to
SDRAM. The generator acts on it in the same clock; no back-pressure is
possible (the write has already happened).

### 3.3 Video FIFO handshake

`video_data_req` asserts while the internal FIFO has room for at least
one 32-bit word. `video_data_valid` pulses for one `clk` when the memory
controller delivers a word; the rising edge latches
`video_data_in` into the FIFO tail. This matches the contract of
`apple2_memory` §3.5.

### 3.4 Soft-switch routing

`SW_HIRES_in` and `SW_TEXT_in` come from `apple2_memory` **after** the
MIXED-mode override (§8.4 of memory doc). The generator uses these
values directly — it does not re-implement mixed-mode logic.

All other video switches come straight from the soft-switch block.

---

## 4. Module Hierarchy

```
apple2_video
├── vga_timing.v        § 5   HSYNC/VSYNC/DE + v_scan_line + pix_ce
├── pixel_fifo.v        § 6   32-bit × N-word FIFO (clk → pix domain)
├── snoop_unit.v        § 7   CPU-write snoop → SCB/palette BRAM
├── scb_bram.v          § 7.2 200-byte SCB store
├── palette_bram.v      § 7.3 16 × 16 × 12-bit palette store
├── char_rom.v          § 8   4 KB primary + alternate character ROM
├── legacy_renderer.v   § 9   TEXT/LORES/HIRES/DHIRES pixel producer
├── shr_renderer.v      § 10  SHR 320/640 pixel producer + color-fill
├── mode_mux.v          § 11  Select legacy vs. SHR pixel stream
└── rgb_out.v           § 12  Final 4:4:4 RGB + HSYNC/VSYNC/DE pads
```

Signal flow:

```
  cpu_addr/din/rw/stb ─┐
                       ├─► snoop_unit ─► scb_bram
                       │                 palette_bram
                       ▼
                    v_scan_line ─┐
  vga_timing ──────► pix_ce      │
                    DE/HSYNC/VSYNC│
                                  │
  video_data_in  ──► pixel_fifo ──┼──► legacy_renderer ──┐
                                  │                       ├─► mode_mux ─► rgb_out ─► vga_*
                                  └──► shr_renderer    ──┘
                                           ▲
                                   scb_bram│palette_bram
                                           ▼
                                      irq_scanline (SCB.bit6)
```

---

## 5. VGA Timing — `vga_timing`

Drives the standard VGA 640×480 @ 60 Hz timing:

| Parameter     | Pixels / lines |
|---------------|---------------:|
| H active      | 640            |
| H front porch |  16            |
| H sync pulse  |  96            |
| H back porch  |  48            |
| **H total**   | **800**        |
| V active      | 480            |
| V front porch |  10            |
| V sync pulse  |   2            |
| V back porch  |  33            |
| **V total**   | **525**        |
| Pixel clock   | 25.175 MHz     |

### 5.1 Counters

- `pix_cnt[1:0]` — 0..3 system clocks per pixel; `pix_ce = (pix_cnt==0)`.
- `hc[9:0]` — horizontal pixel counter 0..799, advances on `pix_ce`.
- `vc[9:0]` — line counter 0..524, advances when `hc` wraps. Also
  surfaced on the module boundary as `vc_out[9:0]` for verification and
  external monitoring (see `apple2_top_test_plan.md` TC-VID-02/03).
- `v_scan_line = vc[8:0]` (bit 9 is never used for valid lines).

### 5.2 Sync and data-enable

Per industry standard for 640×480@60Hz:
- HSYNC active-low between `hc = 656..751`
- VSYNC active-low between `vc = 490..491`
- DE = (`hc < 640`) && (`vc < 480`)

### 5.3 Scan-line bands (Apple → VGA mapping)

200 Apple lines are doubled onto 400 VGA lines with 40-line top and
40-line bottom borders:

| VGA line range | Meaning                                  |
|----------------|------------------------------------------|
| 0   – 39       | top border (force black)                 |
| 40  – 439      | active area → Apple line `(vc-40)>>1`    |
| 440 – 479      | bottom border (force black)              |
| 480 – 524      | vertical blanking                        |

In legacy modes only 192 Apple scan lines (0–191) carry valid pixel
data. Apple lines 192–199 fall below the graphics region and are forced
black by the memory controller (no FIFO data is delivered for those
lines).

`v_scan_line[0]` is the "refill / replay" phase bit (refill on 0, replay
on 1). The same bit is consumed by the memory controller to suppress
duplicate fetches on replay lines (memory doc §8.3).

### 5.4 Interrupts

- `irq_vbl` pulses once per frame at the start of vertical blanking
  (`vc == 480`, `hc == 0`).
- `irq_scanline` is generated in `shr_renderer` (§10.4), not here.

### 5.5 `v_blanking` output

`v_blanking = (vc < 40) || (vc >= 440)`. This covers both border bands
and the VGA blanking interval. Exported as a dedicated port so the memory
controller's arbiter can suppress video DMA without re-decoding VGA
timing constants (memory doc §3.5).

---

## 6. Pixel FIFO — `pixel_fifo`

A small synchronous FIFO storing 32-bit words from the memory controller
until the renderers consume them.

### 6.1 Shape

| Parameter       | Value                     |
|-----------------|---------------------------|
| Data width      | 32 bits                   |
| Depth           | **64 words** (256 bytes)  |
| Read domain     | `clk` + `pix_ce` (legacy) / `pix_ce/2` (SHR 320) |
| Write domain    | `clk`                     |
| Back-pressure   | `video_data_req = !full && vga_active` |

Depth rationale: one full Apple line is 40 words; double-buffering one
line is 80 words. 64 words is a safe single-line buffer with some
head-room for burst timing jitter (worst-case 48-word bursts during SHR
palette-refresh under the old design; under the current design the
worst case is 40 words because SCB/palette never DMA).

### 6.2 Control

- Writes are unconditional when `video_data_valid=1` (the memory
  controller is responsible for obeying `video_data_req`).
- Reads fire from either `legacy_renderer` or `shr_renderer` via a
  common `fifo_pop` signal gated by `DE && vga_active` and the
  currently active Apple-line phase.
- `video_data_req` de-asserts while `vga_active=0` (vertical blanking
  or border) so the memory controller's SHR sequencer naturally idles.

### 6.3 Reset and mode switch

A mode switch (SHR ↔ legacy) drains the FIFO: on the clock after
`SW_SHR_EN` toggles, `fifo_reset=1` is pulsed. The memory controller
starts the new sequence from the next scan line.

---

## 7. CPU Write Snoop — `snoop_unit`

Maintains local copies of SHR SCB and palette data from CPU writes
without consuming SDRAM video bandwidth.

### 7.1 Snooped address ranges

SHR data lives in bank `$E1` natively, but with SHADOW the CPU may write
the same contents to bank `$01` and the memory controller's video DMA
reads from there (memory doc §7.5.1). The snoop unit must match **both**
banks so that either software convention works:

| Region             | Bank `$E1`           | Bank `$01` (shadowed)  |
|--------------------|----------------------|-------------------------|
| SCB (200 B)        | `$E1_9D00`–`$E1_9DC7`| `$01_9D00`–`$01_9DC7`  |
| Reserved           | `$E1_9DC8`–`$E1_9DFF`| `$01_9DC8`–`$01_9DFF`  |
| Palette (512 B)    | `$E1_9E00`–`$E1_9FFF`| `$01_9E00`–`$01_9FFF`  |

The match equation uses only bits `[23:16]`, `[15:8]`, and `[7:0]` of
`cpu_addr`:

```verilog
wire scb_hit = (cpu_addr[15:0] >= 16'h9D00) && (cpu_addr[15:0] <= 16'h9DC7)
            && (cpu_addr[23:16]==8'hE1 || cpu_addr[23:16]==8'h01);
wire pal_hit = (cpu_addr[15:8] == 8'h9E)                // $9E00..$9EFF
            && (cpu_addr[23:16]==8'hE1 || cpu_addr[23:16]==8'h01);
wire pal_hit_2 = (cpu_addr[15:8] == 8'h9F)              // $9F00..$9FFF
            && (cpu_addr[23:16]==8'hE1 || cpu_addr[23:16]==8'h01);
```

A write is latched when `cpu_write_stb && !cpu_rw && (scb_hit || pal_hit
|| pal_hit_2)`.

### 7.2 SCB BRAM (`scb_bram`)

- Shape: 200 × 8 bits (rounded up to 256 × 8 for BRAM-friendly
  indexing); indexed by `cpu_addr[7:0]` on write, by the current Apple
  line `L` on read.
- One read port (to `shr_renderer`), one write port (from snoop).
- SCB[L] is fetched once per Apple line at the start of the refill phase
  (`v_scan_line[0]==0`) and held in a scan-line register for the rest
  of the line.

### 7.3 Palette BRAM (`palette_bram`)

- Shape: 16 palettes × 16 colours × 12 bits (RGB444). In hardware this
  is organised as 256 × 12 bits (or 256 × 16 with 4 bits ignored),
  indexed by `{palette_idx[3:0], color_idx[3:0]}`.
- **Write path**: CPU writes two bytes per colour (`$9E00 + pal×32 +
  col×2` = high byte `{0000, R}`, `+1` = low byte `{G, B}`). The snoop
  unit packs both halves into the 12-bit BRAM word. Until both halves
  are written, the old value is retained (a small 2-bit "halves-valid"
  table can be kept per colour if bit-perfect Apple IIGS behaviour is
  required; otherwise accept one-cycle glitches during the two-byte
  write sequence — Apple IIGS hardware has the same hazard).
- **Read path**: one port, addressed by the current pixel's
  `{palette_idx, color_idx}` from `shr_renderer`.

### 7.4 Reset

Global reset clears all SCB entries to `0` and all palette entries to
`0` (black). Software is expected to initialise both before enabling
SHR — the same requirement as on real IIGS hardware.

---

## 8. Character ROM — `char_rom`

**RTL file:** `rtl/char_rom.v`
**Hex image:** `rtl/charmap.hex`
**Archive baseline:** [rtl_archive/charmap_space.v](../../rtl_archive/charmap_space.v)

The character ROM is instantiated **inside** `apple2_video` as a 4 KB
synchronous BRAM. It replaces the former external `charmap_space.v` in
the archive baseline.

### 8.0 Module interface

```verilog
module char_rom (
    input             clock,
    input  [11:0]     address,
    input             rden,
    output reg [7:0]  q
);
```

| Port       | Width | Direction | Description                                       |
|------------|:-----:|:---------:|---------------------------------------------------|
| `clock`    | 1     | in        | System clock (`clk`), same as all other sub-modules |
| `address`  | 12    | in        | Byte address into the 4 KB glyph ROM image        |
| `rden`     | 1     | in        | Read enable — qualifies `address`                 |
| `q`        | 8     | out       | Glyph row data, registered (1-cycle latency)      |

The module contains a single `reg [7:0] char_buffer[0:4095]` array
initialised via `$readmemh` from the hex image file. A `always @(posedge
clock)` block drives `q` on each enabled read — synthesis infers a
single BRAM18 (or equivalent) with no write port.

### 8.1 Address decoding

```
char_rom_addr[11] = SW_ALTCHAR
char_rom_addr[10] = char_byte[7] & ~flash_clk   // inverse/flashing
char_rom_addr[9]  = char_byte[6] & (char_byte[7] | SW_ALTCHAR)
char_rom_addr[8:3] = char_byte[5:0]
char_rom_addr[2:0] = video_char_line[2:0]       // scan-line within cell
```

The output is the 7-pixel glyph row (bit 7 unused / reserved).

### 8.2 Flash clock

`flash_clk` toggles at ~2 Hz, derived by dividing the VSYNC pulse
counter by 32 (30 Hz VSYNC gives ~1 Hz; use 16 for ~1.9 Hz, acceptable).

---

## 9. Legacy Renderer — `legacy_renderer`

Consumes FIFO words and produces a stream of 4-bit colour indices on
`pix_ce`. Active when `!SW_SHR_EN`.

### 9.1 Mode selection

| Mode   | Active when                           |
|--------|----------------------------------------|
| TEXT40 | `SW_TEXT_in && !SW_80VID`              |
| TEXT80 | `SW_TEXT_in && SW_80VID`               |
| LORES  | `!SW_TEXT_in && !SW_HIRES_in`          |
| HIRES  | `SW_HIRES_in && !(SW_80VID && SW_AN3)` |
| DHIRES | `SW_HIRES_in && SW_80VID && SW_AN3`    |

MIXED is already folded into `SW_TEXT_in` / `SW_HIRES_in` by the memory
controller (memory doc §8.4).

### 9.2 Word-to-pixel shifting

Each 32-bit FIFO word is `{MAIN+1, AUX+1, MAIN+0, AUX+0}` (after the
A0↔A16 shuffle in the memory controller, see memory doc §6). Per mode:

- **TEXT40 / LORES / HIRES**: consume `MAIN+0` then `MAIN+1` (two bytes
  per word); ignore AUX. The FIFO provides four bytes per word so one
  word covers two character cells (TEXT) or two 7-pixel groups (HIRES).
- **TEXT80**: alternately pick from MAIN (odd col) and AUX (even col);
  one word = 4 character cells.
- **DHIRES**: interleave AUX+0, MAIN+0, AUX+1, MAIN+1 → 28 pixels per
  word (4 × 7-bit bytes, LSB-first).

A 32-bit shift register feeds a 4-pixel fan-out per `pix_ce`.

### 9.3 TEXT / LORES decode

- **TEXT**: for each character byte, index `char_rom` with
  `{SW_ALTCHAR, flash_bit, charset_bit, char_byte[5:0],
  video_char_line}` → 7-pixel glyph row; foreground = `SW_TBCOLOR[7:4]`,
  background = `SW_TBCOLOR[3:0]` (defaults to white-on-black = `$F0`
  when `SW_TBCOLOR` has not been written; matches IIGS power-on state).
- **LORES**: the low nibble of the byte fills the top half of the
  character row, the high nibble the bottom half (switch at
  `video_char_line==3`).

### 9.4 HIRES decode (NTSC-artifact)

A 4-bit shift window over the pixel stream is looked up in a small ROM
implementing the artifact-colour table (reuse the lookup table from the
archive baseline
[rtl_archive/charmap_space.v](../../rtl_archive/charmap_space.v)
or equivalent). The `hi_bit` (bit 7 of
each HIRES byte) selects between the two colour pairs (purple/green vs.
blue/orange).

### 9.5 DHIRES decode

4-bit sliding-window colour: each nibble in the 28-pixel output stream
indexes the 16-colour palette directly (same table as LORES).

### 9.6 Output

`legacy_pixel[3:0]` — 4-bit index into the 16-colour fixed palette
(§12.2) on every `pix_ce`.

---

## 10. SHR Renderer — `shr_renderer`

Active when `SW_SHR_EN && !in_border_band && !in_blanking`.

### 10.1 Per-line setup

At `vc == (first active line)` and every subsequent refill phase
(`v_scan_line[0]==0`):
1. Compute `apple_line = (vc - 40) >> 1`, range 0..199.
2. Read `SCB[apple_line]` from `scb_bram`.
3. Latch into `scb_reg[7:0]`. The seven relevant fields are:
   - `res_640    = scb_reg[7]`
   - `irq_enable = scb_reg[6]`
   - `color_fill = scb_reg[5]`
   - `pal_idx    = scb_reg[3:0]`

### 10.2 Pixel unpacking

Each FIFO word contains 4 bytes of pixel data (`$E1_2000 + L*160 + k`,
`k ∈ {0,1,2,3}` across four consecutive words). Unpacking per byte:

- **320 mode (res_640=0)**: two 4-bit nibbles, high first →
  `color_idx = byte[7:4]`, then `byte[3:0]`. Each nibble drives two
  VGA pixels (pixel doubling, since 320 Apple px × 2 = 640 VGA px).
- **640 mode (res_640=1)**: four 2-bit fields, MSB first, with position
  selecting the palette quadrant:

  | Position in byte | Bits      | color_idx |
  |------------------|-----------|-----------|
  | 0                | byte[7:6] | `{10, byte[7:6]}` |
  | 1                | byte[5:4] | `{11, byte[5:4]}` |
  | 2                | byte[3:2] | `{00, byte[3:2]}` |
  | 3                | byte[1:0] | `{01, byte[1:0]}` |

### 10.3 Color-Fill (320 mode only)

When `color_fill=1` and the decoded `color_idx == 4'h0`, substitute the
previously-emitted colour instead of palette entry 0. Reset the
"previous" register to **black** at the start of every Apple line
(per spec — the first pixel must not be `0`, so black is a safe default
if software violates).

### 10.4 Scan-line interrupt

When `irq_enable=1` for the current `apple_line`, assert `irq_scanline`
for one `clk` at `hc==0` of the first VGA line of that Apple line
(i.e. the refill line). The interrupt is level-latched in the
soft-switch block at `$C023` (VGCINT) and must be cleared by CPU write
(handled outside this module).

### 10.5 Palette lookup

For every pixel, the renderer presents
`{pal_idx, color_idx}` to `palette_bram` and reads back a 12-bit RGB444
colour. Output: `shr_pixel[11:0]`.

### 10.6 Monochrome mode

When `SW_SHR_MONO=1`, the renderer replaces the palette lookup with a
1-bit intensity derived from `color_idx[0]` (or any monochrome policy
TBD). This matches NEWVIDEO bit 5.

---

## 11. Mode Mux — `mode_mux`

Selects between `legacy_pixel[3:0]` (indexed colour) and
`shr_pixel[11:0]` (direct RGB) based on `SW_SHR_EN` and the current
VGA line band.

### 11.1 Legacy → 12-bit

The 4-bit legacy colour index is expanded through a fixed 16 × 12-bit
ROM implementing the canonical Apple II palette (Black, Magenta,
Dark Blue, Purple, Dark Green, Dark Gray, Medium Blue, Light Blue,
Brown, Orange, Light Gray, Pink, Light Green, Yellow, Aquamarine,
White). Values taken from
[apple2-standard-video-reference.md](../docs_architecture/apple2-standard-video-reference.md).

### 11.2 Border

In border bands (`vc<40`, `vc>=440`, `hc>=640`) force black
(`12'h000`). In legacy modes, Apple lines 192–199 also produce black
(no FIFO data). `vga_de` follows the VGA timing block.

### 11.3 Mono override

`SW_MONOCOLOR=1` → force `G=intensity, R=0, B=0` (green phosphor) or
equivalent monochrome policy (TBD — matches real IIGS behaviour).

---

## 12. RGB Output — `rgb_out`

Registers the 12-bit RGB and the three sync/DE signals onto the output
pads, adding one cycle of pipelining so the FPGA output flop is as
close to the pad as possible.

### 12.1 Ports driven

- `vga_r[3:0]`, `vga_g[3:0]`, `vga_b[3:0]` — registered
- `vga_hsync`, `vga_vsync` — registered, polarity matches monitor
  expectation (active-low for 640×480@60)
- `vga_de` — registered

### 12.2 Fixed 16-colour palette (legacy)

See [apple2-standard-video-reference.md §4](../docs_architecture/apple2-standard-video-reference.md).
The table is instantiated as a case statement or a 16 × 12-bit ROM.

---

## 13. Reset Behaviour

After `reset_n` rising edge:

| Signal           | Value          |
|------------------|----------------|
| `vc`, `hc`       | 0              |
| FIFO             | empty          |
| `scb_bram`       | all-zero       |
| `palette_bram`   | all-zero (black) |
| `vga_r/g/b`      | 0              |
| `vga_hsync/vsync`| inactive (high)|
| `irq_vbl`        | 0              |
| `irq_scanline`   | 0              |
| `v_blanking`     | 1 (vc=0 is in border) |

The first `v_scan_line` rising edge delivered to `apple2_memory` is
line 0; the memory controller begins delivering pixel data as soon as
`video_data_req` first asserts.

---

## 14. Timing Budget

| Path                                           | Target      |
|------------------------------------------------|-------------|
| `clk` period                                   | 9.93 ns     |
| `pix_ce` period                                | 39.72 ns    |
| Pixel fan-out (FIFO → shift → RGB pad)        | ≤ 2 `clk`   |
| Snoop write → BRAM                             | 1 `clk`     |
| SCB read (start of Apple line)                 | 1 `clk`     |
| Palette read → pad                             | 2 `clk`     |

With a 10 clk/word SDRAM burst (memory doc §5), the worst-case sustained
demand is 40 words per Apple line (fetched once, replayed for the second
VGA line) × 200 Apple lines = 8 000 32-bit reads per frame ≈ 0.48 M
reads/s, well under the 15.5 MB/s video budget.

---

## 15. Verification

The verification plan covers each renderer independently and the full
integration.

1. **VGA timing** — waveform check of `hsync`, `vsync`, `de`, and
   `v_scan_line` against the CVT-RB table for 640×480@60.
2. **Character ROM** — sweep all 256 codes × 8 rows × 2 char-sets and
   compare against a golden hex dump.
3. **TEXT40 / TEXT80** — render known pages from a reference emulator,
   compare against PNG.
4. **LORES** — full-screen colour bars.
5. **HIRES** — artifact-colour test pattern (single-pixel streaks) and
   a known image (Apple logo).
6. **DHIRES** — 4-pixel sliding window sweep.
7. **MIXED** — verify TEXT overlays at VGA lines 360–423
   (Apple lines 160–191 × 2 + 40-line border offset) regardless of
   underlying graphics mode.
8. **SHR 320 / 640** — unit tests that pre-fill `scb_bram` and
   `palette_bram` via the snoop path, then feed a golden pixel stream
   and compare RGB output against a known frame.
9. **Color-Fill** — verify `color_idx=0` substitution, first-pixel
   clamp, and reset at Apple line boundary.
10. **Scan-line IRQ** — program SCB[L].6=1 for several L, verify
    `irq_scanline` fires exactly once per frame per enabled line at the
    start of the correct VGA line.
11. **Snoop coverage** — write every SCB byte and every palette byte
    through the CPU bus, confirm BRAM contents via read-back (debug
    port or test hook).
12. **SHADOW snoop** — repeat the snoop tests writing to bank `$01`
    instead of `$E1` and confirm identical BRAM state.
13. **FIFO under-run** — delay `video_data_valid` (simulate SDRAM
    stall) and verify the renderer freezes the current pixel rather
    than reading garbage, and that after recovery the output resumes
    without permanent mis-alignment.

---

## 16. Open Items / Future Work

- **NTSC artifact palette**: the HIRES artifact-colour table currently
  duplicates the one in the archive baseline `charmap_space.v`. A future
  cleanup should factor it into a shared package.
- **640-mode dithering**: Apple IIGS hardware does a 1-pixel NTSC
  filter on the 640 output; our current design passes raw palette
  colours. If a future deliverable requires bit-perfect reproduction
  on analog monitors we can add a filter stage in `shr_renderer`.
- **Borders**: real IIGS lets software colour the border via `$C034`.
  Current design forces black. Add a small 4-bit register and a
  lookup through the legacy fixed palette when required.
- **Monochrome policy**: the exact monochrome transform for SHR and
  legacy under `SW_MONOCOLOR` is TBD (monochrome green vs. NTSC
  luminance). Tests 4–6 and 8 should be revisited when the policy is
  frozen.
