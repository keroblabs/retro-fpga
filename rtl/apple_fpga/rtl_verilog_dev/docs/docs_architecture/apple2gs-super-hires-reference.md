# Apple IIgs Super Hi-Res Graphics Reference

Source: Reconstructed from *Apple IIgs Hardware Reference* (`GSHARDWAREREF.md`),
Chapter 4 — "Super Hi-Res graphics" section. The original document was OCR'd
from the printed manual; this file restores the text into a clean, structured
reference for the emulator/RTL implementation.

---

## 1. Overview

Super Hi-Res is a graphics mode introduced with the Apple IIgs and not present
on earlier Apple II models. It is implemented primarily by the **VGC** (Video
Graphics Controller). When Super Hi-Res is enabled, the VGC takes over sole
access to the video buffers; the Mega II no longer drives the display.

Capabilities:

| Feature | Value |
|---|---|
| Horizontal resolution | 320 or 640 pixels (selectable per scan line) |
| Vertical resolution | 200 scan lines |
| Color depth | 12-bit color (4096 possible colors) |
| Palettes | 16 palettes of 16 colors each |
| Colors per scan line | Up to 16 (320 mode) / 4 (640 mode) |
| Colors per frame | Up to 256 (16 palettes × 16 colors) |
| Special modes | Color Fill (320 only), Dithering (640) |
| Interrupts | Per-scan-line interrupt |
| Display buffer | Linear, contiguous, byte-aligned pixels |

The display buffer lives in slow RAM bank `$E1` (auxiliary 64 K bank), in the
contiguous range **`$2000`–`$9FFF`**. It overlaps the legacy Double Hi-Res
buffer area, but leaves all other Apple II graphics/text buffers untouched.

---

## 2. Enabling Super Hi-Res — The New-Video Register (`$C029`)

The New-Video register selects between legacy Apple II video and Super Hi-Res,
and reconfigures the memory map so the VGC sees one linear buffer.

> **Warning:** This register contains unrelated control bits. Always use a
> read-modify-write sequence; never write a literal value blindly.

### 2.1 Bit layout

| Bit | Name | Function |
|----:|------|----------|
| 7   | Mode select | `0` = legacy Apple II video (Mega II drives display); `1` = Super Hi-Res enabled (all legacy modes disabled). |
| 6   | Memory map  | `0` = standard 128 K Apple IIe map. `1` = linear Super Hi-Res buffer at `$2000`–`$9D00`. When bit 7 = 1, this bit is overridden. |
| 5   | DHR mono    | `0` = Double Hi-Res in 16 colors (140×192). `1` = Double Hi-Res in monochrome (560×192). |
| 4–1 | —           | Reserved; do not modify. |
| 0   | Bank latch  | `0` = enable 17th-address-bit (data bit 0) bank select per Table 4-18. `1` = ignore the 17th address bit. |

> Set bit 6 to **0** whenever using Double Hi-Res. Otherwise the display will
> not function correctly.

### 2.2 Bit 0 — Bank Latch (Table 4-18)

| Bit 0 | Data bit 0 | Memory bank enabled |
|------:|:----------:|---------------------|
| 0 | 1 | Auxiliary |
| 0 | 0 | Determined by the standard memory configuration soft switches |
| 1 | (ignored) | — |

### 2.3 Resolution selection

The 320- vs. 640-pixel choice is **not** in this register; it is part of each
scan line's control byte (see §4). When bit 7 = 1, every scan line picks its
own width.

---

## 3. The Super Hi-Res Display Buffer Layout

When Super Hi-Res is active, the buffer (in bank `$E1`) is laid out as:

```
$2000 ┌──────────────────────────────────────────┐
      │  Pixel data                              │
      │  200 scan lines × 160 bytes = 32 000     │
      │  ($2000 .. $9CFF)                        │
$9D00 ├──────────────────────────────────────────┤
      │  Scan-line control bytes (SCB)           │
      │  200 bytes  ($9D00 .. $9DC7)             │
$9DC8 ├──────────────────────────────────────────┤
      │  Reserved (56 bytes)  do NOT modify      │
$9E00 ├──────────────────────────────────────────┤
      │  Color palettes                          │
      │  16 palettes × 32 bytes = 512            │
      │  ($9E00 .. $9FFF)                        │
$9FFF └──────────────────────────────────────────┘
```

Each scan line uses **160 bytes** (`$A0`). `$2000` is the upper-left corner;
`$9CFF` is the lower-right corner. The byte offset for line *L* is
`$2000 + L × $A0`.

---

## 4. Scan-Line Control Bytes (SCB) — `$9D00`–`$9DC7`

There is one 8-bit SCB per scan line. The SCB for line *L* (0 ≤ L ≤ 199) is
located at `$9D00 + L`. The SCB selects per-line:

* the palette (one of 16) used for that line,
* Color Fill mode (320 only),
* a scan-line interrupt,
* horizontal resolution (320 or 640).

> **Warning:** Use a read-modify-write sequence when changing SCB bits.

### 4.1 SCB bit layout

| Bit | Function |
|----:|----------|
| 7   | Resolution: `1` = 640 pixels, `0` = 320 pixels |
| 6   | Interrupt: `1` = generate scan-line IRQ at start of this line |
| 5   | Color Fill: `1` = enabled (320 mode only; ignored in 640 mode) |
| 4   | Reserved — write 0 |
| 3–0 | Palette number (`$0`–`$F`) used for this scan line |

### 4.2 Reserved tail of the SCB page

Only the first 200 bytes (`$9D00`–`$9DC7`) of the page at `$9D00` are SCBs.
The remaining 56 bytes (`$9DC8`–`$9DFF`) are reserved for future Apple use
and **must not be modified** for forward compatibility.

---

## 5. Color Palettes — `$9E00`–`$9FFF`

The palette area holds **16 palettes**, each containing **16 colors**, with
**2 bytes per color** (32 bytes per palette, 512 bytes total). Each color
begins on an even address.

### 5.1 12-bit color encoding

A color is a 12-bit value packed into 2 bytes as three 4-bit components:

```
              high byte                  low byte
        ┌─────────────────────┐    ┌─────────────────────┐
 bits:  │ 7 6 5 4 │ 3 2 1 0   │    │ 7 6 5 4 │ 3 2 1 0   │
        │  0 0 0 0│   RED     │    │  GREEN  │   BLUE    │
        └─────────────────────┘    └─────────────────────┘
```

* High byte: upper nibble = 0 (reserved), lower nibble = **Red** intensity (0–15)
* Low byte:  upper nibble = **Green** intensity (0–15), lower nibble = **Blue** intensity (0–15)

Each component has 16 intensity levels, giving 16³ = **4096 distinct colors**.

### 5.2 Palette / color address map (Table 4-20)

| Palette | Color $0 | Color $1 | … | Color $E | Color $F |
|--------:|----------|----------|---|----------|----------|
| `$0` | `$9E00–01` | `$9E02–03` | … | `$9E1C–1D` | `$9E1E–1F` |
| `$1` | `$9E20–21` | `$9E22–23` | … | `$9E3C–3D` | `$9E3E–3F` |
| `$2` | `$9E40–41` | `$9E42–43` | … | `$9E5C–5D` | `$9E5E–5F` |
| …    | …          | …          | … | …          | …          |
| `$F` | `$9FE0–E1` | `$9FE2–E3` | … | `$9FFC–FD` | `$9FFE–FF` |

General formula for palette *P*, color *C* (each 0–15):

```
addr = $9E00 + (P × 32) + (C × 2)
```

The palette referenced by each scan line's SCB (bits 3–0) is used to map that
line's pixel indices to RGB.

---

## 6. Pixel Data — `$2000`–`$9CFF`

Pixel data are stored linearly: `$2000` is the top-left of the screen,
`$9CFF` is the bottom-right. Each scan line is 160 contiguous bytes
(`$A0`). The base address of scan line *L* is `$2000 + L × $A0`.

### 6.1 Pixel packing

| Bit position in byte | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
|---|---|---|---|---|---|---|---|---|
| **640 mode** | Pixel 1 | Pixel 1 | Pixel 2 | Pixel 2 | Pixel 3 | Pixel 3 | Pixel 4 | Pixel 4 |
| **320 mode** | Pixel 1 | Pixel 1 | Pixel 1 | Pixel 1 | Pixel 2 | Pixel 2 | Pixel 2 | Pixel 2 |

* **320 mode**: 4 bits per pixel, 2 pixels per byte. The 4-bit value selects
  one of the 16 colors of the line's palette directly.
* **640 mode**: 2 bits per pixel, 4 pixels per byte. Each 2-bit value selects
  one of 4 colors *from a specific quadrant of the palette* (see §6.2).

A scan line therefore holds:

* 320 mode: 160 bytes × 2 px = **320 pixels**
* 640 mode: 160 bytes × 4 px = **640 pixels**

### 6.2 640-mode color selection (Table 4-21)

In 640 mode the 16-entry palette is partitioned into four groups of four
colors. Which group a pixel selects from depends on its position within
each successive group of 4 horizontal pixels:

| Pixel position in 4-pixel group | 2-bit value | Palette color |
|---|---|---|
| **Pixel 1** (uses group 3) | 0 | `$8` |
|                            | 1 | `$9` |
|                            | 2 | `$A` |
|                            | 3 | `$B` |
| **Pixel 2** (uses group 4) | 0 | `$C` |
|                            | 1 | `$D` |
|                            | 2 | `$E` |
|                            | 3 | `$F` |
| **Pixel 3** (uses group 1) | 0 | `$0` |
|                            | 1 | `$1` |
|                            | 2 | `$2` |
|                            | 3 | `$3` |
| **Pixel 4** (uses group 2) | 0 | `$4` |
|                            | 1 | `$5` |
|                            | 2 | `$6` |
|                            | 3 | `$7` |

The pattern repeats every 4 pixels across a scan line. Even though each
individual pixel can be one of only 4 colors, a horizontal line as a whole
can use all 16 palette entries.

### 6.3 Dithering (640 mode)

Because each pixel in 640 mode is restricted to 4 colors, the hardware /
programmer can simulate additional hues by alternating two colors on
adjacent pixels. The eye blends the small adjacent dots, producing
intermediate shades. Up to 16 perceived colors can be produced this way on a
single scan line, e.g. alternating red and yellow yields orange.

---

## 7. Color Fill Mode (320 only)

Color Fill is enabled per scan line via SCB bit 5, and is **only** valid in
320-pixel mode. When enabled, color index `$0` in the palette loses its
normal meaning and instead means *"repeat the previous pixel's color"*.

Consequences:

* Only 15 unique colors (`$1`–`$F`) are usable on that line.
* The first pixel of the line **must not** be `$0` — if it is, the resulting
  color is undefined.
* A run of identical color can be drawn by writing the color value at the
  start of the run and `$0` for every subsequent pixel of the run, which
  drastically reduces the bytes needed to fill horizontal regions.

Example — drawing `AAAAAAAAAAAA BBBBBBBBBBBBB CCCCCCCCCCCC` without and with
Color Fill (each letter = one 4-bit pixel):

```
Without Color Fill:  A A A A A A A A A A A A B B B B B B B B B B B B C C C ...
With    Color Fill:  A 0 0 0 0 0 0 0 0 0 0 0 B 0 0 0 0 0 0 0 0 0 0 0 C 0 0 ...
```

Only one byte must be written per color change instead of one byte per pixel.

---

## 8. Scan-Line Interrupts

If SCB bit 6 is set for a given line, the VGC sets the scan-line interrupt
status bit at the **beginning** of that line, raising an IRQ to the CPU.
This allows per-line palette/mode/raster effects (palette swapping, split
screens, mid-frame mode changes, etc.).

Interrupt enable / status / acknowledgement live in the VGC interrupt
registers (covered elsewhere in the IIgs hardware reference, not in this
section). The SCB bit only enables generation per line.

---

## 9. Programming Summary

To put up a Super Hi-Res image:

1. Switch to Super Hi-Res by setting bit 7 of `$C029` (read-modify-write).
   Bit 6 is then automatically treated as `1`, exposing the linear buffer.
2. Write 16 colors (32 bytes) into each palette you intend to use, in
   `$9E00`–`$9FFF`, using the 12-bit RGB encoding of §5.1.
3. Initialize the 200 scan-line control bytes at `$9D00`–`$9DC7`. For each
   line choose: resolution (bit 7), interrupt (bit 6), Color Fill (bit 5,
   320 only), and palette index (bits 3–0). Leave bit 4 as 0.
4. Write pixel data to `$2000`–`$9CFF`, 160 bytes per scan line, packed per
   §6.1. In 640 mode remember the per-pixel palette-quadrant mapping of §6.2.
5. Optionally enable VGC scan-line interrupts to do per-line raster tricks.

To return to legacy Apple II video, clear bit 7 of `$C029`.

---

## 10. Quick Reference

### Memory map (bank `$E1`)

| Range | Size | Purpose |
|-------|-----:|---------|
| `$2000`–`$9CFF` | 32 000 B | Pixel data (200 lines × 160 B) |
| `$9D00`–`$9DC7` | 200 B    | Scan-line control bytes |
| `$9DC8`–`$9DFF` | 56 B     | Reserved (do not modify) |
| `$9E00`–`$9FFF` | 512 B    | 16 palettes × 16 colors × 2 B |

### Key registers

| Address | Name | Role |
|---------|------|------|
| `$C029` | New-Video | Master enable + memory-map mode (bit 7), DHR color/mono (bit 5), bank latch (bit 0) |
| `$9D00 + L` | SCB(L) | Per-line resolution / interrupt / fill / palette |
| `$9E00 + 32·P + 2·C` | Palette | 12-bit RGB color C in palette P |
| `$2000 + 160·L` | Pixel row | Start of scan line L |

### Pixel math

| Mode | Bits/pixel | Pixels/byte | Pixels/line | Colors per pixel |
|-----:|-----------:|------------:|------------:|-----------------:|
| 320  | 4          | 2           | 320         | 16 (any palette entry) |
| 640  | 2          | 4           | 640         | 4 (from a fixed palette quadrant) |
