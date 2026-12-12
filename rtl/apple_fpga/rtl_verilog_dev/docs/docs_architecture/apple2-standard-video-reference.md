# Apple II Standard Video Reference (TEXT / LORES / HIRES / DHIRES)

Source: Reconstructed from the *Apple IIgs Hardware Reference* (Chapter 4,
"Standard Apple II graphics modes") and cross-checked against the internal
notes in `apple_video_reference_2026-01-10.md`,
`apple_hires_address_pattern_clarification.md`, and
`apple_video_doc_review_2026-01-11.md`.

This document describes only the *standard* Apple II video modes inherited by
the IIe and IIgs: 40- and 80-column text, Lo-Res graphics, Hi-Res graphics,
and Double Hi-Res graphics. It is a hardware/architectural reference (memory
maps, bit layouts, soft switches, color rules); it intentionally omits any
VGA, FPGA, or RTL-implementation detail.

Companion document for the IIgs-only mode:
[apple2gs-super-hires-reference.md](apple2gs-super-hires-reference.md).

---

## 1. Overview

The Apple II video subsystem supports five standard display modes, all driven
from main (and optionally auxiliary) RAM through a fixed video DMA scanner.

| Mode | Resolution | Colors | Memory | Base addr (Page 1) | Available on |
|------|------------|--------|--------|--------------------|--------------|
| 40-column text | 40 × 24 chars | Mono | 1 KB | `$0400` | All |
| 80-column text | 80 × 24 chars | Mono | 2 KB (main + aux) | `$0400` (both banks) | IIe / IIgs |
| Lo-Res graphics | 40 × 48 blocks | 16 fixed | 1 KB | `$0400` | All |
| Hi-Res graphics | 280 × 192 (or 140 × 192 color) | 6 NTSC artifact | 8 KB | `$2000` | All |
| Double Hi-Res | 560 × 192 (or 140 × 192 color) | 16 fixed | 16 KB (main + aux) | `$2000` (both banks) | IIe / IIgs |

Visible field is 192 lines (text/graphics) or 24 character rows. Mixed mode
replaces the bottom 4 character rows (32 scan lines) of any graphics display
with text.

Page 2 addresses are obtained by adding `$0400` (text/Lo-Res) or `$2000`
(Hi-Res) to the Page 1 base. 80-column text and Double Hi-Res have only one
page.

---

## 2. Soft Switches

All soft switches occupy the I/O page `$C000`–`$C0FF`. The video-related ones
fall into two groups: *write-toggled* mode switches (action occurs on access;
data is irrelevant) and *read-status* switches (return state in bit 7).

### 2.1 Mode-control switches (write or read/write)

| Addr | Name | Effect |
|------|------|--------|
| `$C000` | CLR80COL (W) | Disable 80-column store |
| `$C001` | SET80COL (W) | Enable 80-column store |
| `$C00C` | CLR80VID (W) | Disable 80-column hardware (40-col text) |
| `$C00D` | SET80VID (W) | Enable 80-column hardware |
| `$C00E` | CLRALTCHAR (W) | Primary character set (flashing uppercase) |
| `$C00F` | SETALTCHAR (W) | Alternate character set (MouseText, no flashing) |
| `$C050` | TXTCLR (R/W) | Select graphics (or mixed if MIXSET on) |
| `$C051` | TXTSET (R/W) | Select text only |
| `$C052` | MIXCLR (R/W) | Clear mixed mode |
| `$C053` | MIXSET (R/W) | Select mixed mode |
| `$C054` | TXTPAGE1 (R/W) | Select text Page 1 |
| `$C055` | TXTPAGE2 (R/W) | Select text Page 2 (or aux Page 1 if SET80COL on) |
| `$C056` | LORES (R/W) | Select Lo-Res graphics |
| `$C057` | HIRES (R/W) | Select Hi-Res (or DHR if SETAN3 on) |
| `$C05E` | SETAN3 (R/W) | AN3 line active — enables DHR with HIRES |
| `$C05F` | CLRAN3 (R/W) | AN3 line inactive |

### 2.2 Status (read-only, bit 7 = state)

| Addr | Name | Bit 7 = 1 means |
|------|------|----------------|
| `$C018` | RD80COL | 80-column store enabled |
| `$C019` | RDVBL | **Not** in vertical blanking |
| `$C01A` | RDTEXT | Text mode enabled |
| `$C01B` | RDMIX | Mixed mode enabled |
| `$C01C` | RDPAGE2 | Text Page 2 selected |
| `$C01D` | RDHIRES | Hi-Res mode enabled |
| `$C01E` | ALTCHARSET | Alternate character set in use |
| `$C01F` | RD80VID | 80-column hardware in use |
| `$C046` | RDDHIRES | bit 5 = 0 means DHR mode selected |

### 2.3 Mode combinations (Table 4-8 of the IIgs Hardware Ref)

| AN3 | TEXT | HIRES | 80COL | Resulting display |
|----:|:----:|:-----:|:-----:|------------------|
| —   | 1    | —     | 0     | 40-column text |
| —   | 1    | —     | 1     | 80-column text |
| 1   | 0    | 0     | 0     | Lo-Res + 40-col text (mixed if MIXSET) |
| 1   | 0    | 0     | 1     | Lo-Res + 80-col text |
| 0   | 0    | 0     | 1     | Medium-Res (80-col Lo-Res) |
| 1   | 0    | 1     | 0     | Hi-Res + 40-col text |
| 1   | 0    | 1     | 1     | Hi-Res + 80-col text |
| 0   | 0    | 1     | 1     | Double Hi-Res (16 colour) |

### 2.4 Precedence

`TEXT` takes absolute precedence over `HIRES`/`LORES`. When `TEXT = 1`, the
display is text regardless of the graphics-mode bits. When `TEXT = 0`,
`HIRES` selects Hi-Res vs Lo-Res, and `AN3` further upgrades Hi-Res to
Double Hi-Res. `MIXED` only applies when in a graphics mode and converts the
bottom 4 character rows back to text.

### 2.5 Text window (zero-page parameters)

The active text rectangle is governed by four zero-page bytes:

| Addr | Meaning | 40-col normal | 80-col normal | Max |
|------|---------|--------------:|--------------:|----:|
| `$20` | Left edge | `$00` | `$00` | `$27` / `$4F` |
| `$21` | Width    | `$28` | `$50` | `$28` / `$50` |
| `$22` | Top edge | `$00` | `$00` | `$17` |
| `$23` | Bottom + 1 | `$18` | `$18` | `$18` |

The cursor `(CH, CV)` lives at `$24`, `$25`. Programs that change the window
must keep the cursor inside, otherwise scrolling can write outside the
display page.

---

## 3. Memory Maps

### 3.1 The 40-column "interleaved" line layout (TEXT and Lo-Res)

Both 40-column text and Lo-Res share `$0400`–`$07FF` (Page 1) — the same
1024 bytes. Bytes are stored in *rows of 40*, but the 24 rows are folded
into memory in groups of 3 separated by 8 lines. The repeating 128-byte
block holds three rows; the last 8 bytes of each block (`$x78`–`$x7F`,
`$xF8`–`$xFF`) are unused screen-holes that the hardware can use for
soft-switch I/O.

Row base addresses (Page 1):

```
Row  0: $0400   Row  1: $0480   Row  2: $0500   Row  3: $0580
Row  4: $0600   Row  5: $0680   Row  6: $0700   Row  7: $0780
Row  8: $0428   Row  9: $04A8   Row 10: $0528   Row 11: $05A8
Row 12: $0628   Row 13: $06A8   Row 14: $0728   Row 15: $07A8
Row 16: $0450   Row 17: $04D0   Row 18: $0550   Row 19: $05D0
Row 20: $0650   Row 21: $06D0   Row 22: $0750   Row 23: $07D0
```

Closed-form for character-row *R* (0–23), column *C* (0–39):

```
group    = R mod 8         // 0..7
block    = R div 8         // 0..2
row_base = $0400 + group * $80 + block * $28
addr     = row_base + C
```

Add `$0400` for Page 2 (`$0800`–`$0BFF`).

### 3.2 80-column text

The 80-column display does **not** use Page 2. Instead it pairs Page 1 in
main memory with Page 1 in auxiliary memory at the *same addresses*
(`$0400`–`$07FF` of each bank). On every video cycle the controller fetches
the *same* address from both banks simultaneously:

```
Address $0400:  AUX[$0400] → column 0   |  MAIN[$0400] → column 1
Address $0401:  AUX[$0401] → column 2   |  MAIN[$0401] → column 3
...
Address $0427:  AUX[$0427] → column 78  |  MAIN[$0427] → column 79
```

The auxiliary byte is shifted out first, then the main byte. To write into
the auxiliary half, the program enables `SET80COL` (`$C001`) and uses
`TXTPAGE2` (`$C055`) as the bank selector — auxiliary becomes accessible at
the normal Page 1 addresses while `TXTPAGE2` is on.

### 3.3 Hi-Res (`$2000`–`$3FFF` Page 1, `$4000`–`$5FFF` Page 2)

Hi-Res reuses the text interleaving for *character rows*, but each row holds
**8 scan lines**, each 40 bytes wide. The eight scan lines of a row are
spread across the page in `$0400` strides — i.e. all "subline 0" bytes of
all 24 rows are in the first 1 KB of the page, all "subline 1" bytes in the
second 1 KB, etc.

Hence each Hi-Res scan line *L* (0–191) decomposes as:

```
row     = L div 8          // 0..23  (uses the 64/8/8 row-base table below)
subline = L mod 8          // 0..7

block    = row div 8       // 0..2
group    = row mod 8       // 0..7

row_base = $2000 + group * $80 + block * $28
line_base = row_base + subline * $400
addr      = line_base + col      // col = 0..39
```

Row base addresses (Page 1):

```
Row  0: $2000   Row  1: $2080   Row  2: $2100   Row  3: $2180
Row  4: $2200   Row  5: $2280   Row  6: $2300   Row  7: $2380
Row  8: $2028   Row  9: $20A8   Row 10: $2128   Row 11: $21A8
Row 12: $2228   Row 13: $22A8   Row 14: $2328   Row 15: $23A8
Row 16: $2050   Row 17: $20D0   Row 18: $2150   Row 19: $21D0
Row 20: $2250   Row 21: $22D0   Row 22: $2350   Row 23: $23D0
```

#### Key insight — sublines are `$400` apart, not `$80`

Within one character row, successive scan lines step by `$0400`, not by
`$80`. The `$80` step is *between rows*. For example, the eight scan lines
of row 0 are stored at:

```
Scan line 0: $2000     Scan line 4: $3000
Scan line 1: $2400     Scan line 5: $3400
Scan line 2: $2800     Scan line 6: $3800
Scan line 3: $2C00     Scan line 7: $3C00
```

…and the eight scan lines of row 1 begin at `$2080` (= `$2000 + $80`):

```
Scan line  8: $2080    Scan line 12: $3080
Scan line  9: $2480    Scan line 13: $3480
Scan line 10: $2880    Scan line 14: $3880
Scan line 11: $2C80    Scan line 15: $3C80
```

A handful of verified addresses:

| Scan line | Row | Subline | Row base | Subline offset | Address |
|----------:|----:|--------:|---------:|---------------:|--------:|
| 0   |  0 | 0 | `$2000` | `+$0000` | `$2000` |
| 1   |  0 | 1 | `$2000` | `+$0400` | `$2400` |
| 7   |  0 | 7 | `$2000` | `+$1C00` | `$3C00` |
| 8   |  1 | 0 | `$2080` | `+$0000` | `$2080` |
| 9   |  1 | 1 | `$2080` | `+$0400` | `$2480` |
| 64  |  8 | 0 | `$2028` | `+$0000` | `$2028` |
| 128 | 16 | 0 | `$2050` | `+$0000` | `$2050` |
| 191 | 23 | 7 | `$23D0` | `+$1C00` | `$3FD0` |

For Page 2 add `$2000` to every address (`$4000`–`$5FFF`).

### 3.4 Double Hi-Res (`$2000`–`$3FFF` in main + aux)

Double Hi-Res uses Hi-Res Page 1 in **both** memory banks at the same
addresses. The video controller fetches `addr` from both banks in the same
cycle and shifts out the auxiliary byte first, then the main byte:

```
Address $2000+N:  AUX[$2000+N] → 7 px (cols 0,2,4,…)
                  MAIN[$2000+N] → 7 px (cols 1,3,5,…)
```

40 byte addresses × 2 banks × 7 pixels = **560 pixels** per scan line.

Scan-line address arithmetic is identical to Hi-Res (§3.3). DHR has only
one page.

---

## 4. Text Display

### 4.1 Character cell

Every character occupies a 7-wide × 8-tall pixel cell. The 5×7 glyph is
left-aligned with a one-pixel blank column on each side and one blank scan
line on top, except for descenders and certain MouseText glyphs which use
the full cell.

In 80-column mode the character cell is the same height but only **half as
wide** (≈3.5 pixels per column on the same display), so 80-column text is
not legible on standard NTSC TV sets — it is intended for monitors.

### 4.2 Character byte format (primary set)

```
bit 7: 0 = inverse / flashing, 1 = normal
bit 6: 0 = inverse,            1 = flashing (when bit 7 = 0)
bits 5-0: ASCII code (lower 6 bits)
```

| Hex range | Format | Character class |
|-----------|--------|----|
| `$00`–`$1F` | Inverse | Uppercase letters |
| `$20`–`$3F` | Inverse | Special characters |
| `$40`–`$5F` | Flashing | Uppercase letters |
| `$60`–`$7F` | Flashing | Special characters |
| `$80`–`$9F` | Normal | Uppercase |
| `$A0`–`$BF` | Normal | Special |
| `$C0`–`$DF` | Normal | Uppercase (alias) |
| `$E0`–`$FF` | Normal | Lowercase |

### 4.3 Alternate character set

`SETALTCHAR` (`$C00F`) replaces the flashing band with **MouseText** glyphs
(also displayed inverse) and gives normal-format lowercase. There is no
flashing in the alternate set.

| Hex range | Alternate format | Character class |
|-----------|------------------|----|
| `$00`–`$1F` | Inverse | Uppercase |
| `$20`–`$3F` | Inverse | Special |
| `$40`–`$5F` | Inverse | **MouseText** |
| `$60`–`$7F` | Inverse | Lowercase |
| `$80`–`$BF` | Normal | Uppercase / special |
| `$C0`–`$DF` | Normal | Uppercase |
| `$E0`–`$FF` | Normal | Lowercase |

### 4.4 Flashing

Inverse/normal flashing is driven by an internal ~2 Hz square wave that
toggles the inverse-video bit for character codes in the flashing band
(`$40`–`$7F` of the primary set). The alternate set disables this signal.

### 4.5 Color text (IIgs only)

On the IIgs, register `$C022` selects independent foreground and background
colors for the entire text screen, picked from the 16 standard Apple II
colors (Table 4-3 of the IIgs reference):

```
$C022:  bits 7-4 = text color   (0..F)
        bits 3-0 = background   (0..F)
```

Border color is in the low nibble of `$C034` (high nibble is RTC; use
read-modify-write). On non-IIgs systems text is fixed white-on-blue.

---

## 5. Lo-Res Graphics

### 5.1 Pixel format

Lo-Res reuses the 40-column text memory map (`$0400`–`$07FF`). Each byte
holds **two** stacked 4-bit color blocks that fill the 7×8 character cell
of that row:

```
bits 7-4: bottom block (scan lines 4-7 of the character row)
bits 3-0: top    block (scan lines 0-3 of the character row)
```

Each 4-bit value selects one of 16 fixed colors. With 24 character rows of
2 blocks each, the effective resolution is 40 × 48 colored blocks. Page 2
Lo-Res lives at `$0800`–`$0BFF` but is not supported by ROM firmware.

### 5.2 16-color palette

| Value | Color | Value | Color |
|------:|-------|------:|-------|
| `$0` | Black       | `$8` | Brown |
| `$1` | Magenta / Deep red | `$9` | Orange |
| `$2` | Dark blue   | `$A` | Light gray |
| `$3` | Purple      | `$B` | Pink |
| `$4` | Dark green  | `$C` | Light green |
| `$5` | Dark gray   | `$D` | Yellow |
| `$6` | Medium blue | `$E` | Aquamarine |
| `$7` | Light blue  | `$F` | White |

Colors `$5` and `$A` produce the same gray on most displays. The exact RGB
output depends on the monitor; this table is the canonical Apple II
palette used by the official documentation.

---

## 6. Hi-Res Graphics

### 6.1 Pixel format

Hi-Res is bit-mapped: 40 bytes per scan line × 192 scan lines = 7 680
bytes. Each byte controls a horizontal strip of 7 pixels:

```
bit 7   : palette / phase select for these 7 pixels (does NOT light a pixel)
bits 6-0: 7 visible pixels, bit 0 leftmost
```

A `1` lights the corresponding pixel; a `0` leaves it black. On a
monochrome monitor the result is a 280 × 192 black-and-white display. On an
NTSC color monitor / TV, single-bit patterns produce one of four colored
hues, and adjacent `1` bits produce white; this is described next.

### 6.2 NTSC artifact color (Table 4-15)

The 7-pixel grid coincides with the NTSC color subcarrier such that
isolated pixels develop a chroma derived from their column parity, and the
palette bit (bit 7) selects between two color pairs:

| Lit pattern | bit 7 = 0 | bit 7 = 1 |
|-------------|-----------|-----------|
| Isolated, even column (0, 2, 4, …) | Purple | Blue |
| Isolated, odd column  (1, 3, 5, …) | Green  | Orange |
| Two or more adjacent `1`s | White (palette 1) | White (palette 2) |
| All `0`s | Black (palette 1) | Black (palette 2) |

Because the palette bit acts on a whole 7-pixel byte, the two color pairs
"Purple/Green" and "Blue/Orange" cannot be mixed within a single byte
(this is the source of the Apple II's "color clash" effect).

Effective horizontal color resolution is therefore 140 pixels per line,
even though the monochrome resolution is 280.

### 6.3 Two display pages

Page 1 = `$2000`–`$3FFF`; Page 2 = `$4000`–`$5FFF`. The `HIRES` soft switch
selects Hi-Res mode, and `PAGE2` chooses between them.

---

## 7. Double Hi-Res Graphics

### 7.1 Pixel format

DHR is bit-mapped over the *same* address range as Hi-Res Page 1, but uses
both main and auxiliary RAM (see §3.4). Each byte still contributes its
low 7 bits as 7 pixels (bit 0 leftmost); the high bit is reserved (zero)
and has no effect. Auxiliary bytes appear at columns 0, 2, 4, … and main
bytes at 1, 3, 5, ….

Total: 80 bytes × 7 pixels = **560 monochrome pixels** per scan line, ×
192 lines.

### 7.2 Color: 4-bit-per-pixel sliding window (Table 4-16)

When viewed in color, DHR is interpreted as a stream of 4-bit nibbles
sliding across the screen. Group 4 successive horizontal pixels into one
nibble and look up the resulting 0..15 value in the standard Lo-Res-style
palette (16 colors, same names as §5.2).

To compute the color of pixel column `C` (0–559), divide `C` by 4:

| `C mod 4` | Source byte | Memory bank |
|-----------|-------------|-------------|
| 0 | Even main address (`ab0`) | Aux |
| 1 | Even main address (`mb1`) | Main |
| 2 | Odd  main address (`ab2`) | Aux |
| 3 | Odd  main address (`mb3`) | Main |

The repeating-color encoding for each Lo-Res hue, given as the four
consecutive bytes that solid-fill the screen with that color (Table 4-16):

| Color       | ab0 | mb1 | ab2 | mb3 | 4-bit pattern |
|-------------|----:|----:|----:|----:|---------------|
| Black       | `$00` | `$00` | `$00` | `$00` | 0000 |
| Deep red    | `$08` | `$11` | `$22` | `$44` | 0001 |
| Brown       | `$44` | `$08` | `$11` | `$22` | 0010 |
| Orange      | `$4C` | `$19` | `$33` | `$66` | 0011 |
| Dark green  | `$22` | `$44` | `$08` | `$11` | 0100 |
| Dark gray   | `$2A` | `$55` | `$2A` | `$55` | 0101 |
| Green       | `$66` | `$4C` | `$19` | `$33` | 0110 |
| Yellow      | `$6E` | `$5D` | `$3B` | `$77` | 0111 |
| Dark blue   | `$11` | `$22` | `$44` | `$08` | 1000 |
| Purple      | `$19` | `$33` | `$66` | `$4C` | 1001 |
| Light gray  | `$55` | `$2A` | `$55` | `$2A` | 1010 |
| Pink        | `$5D` | `$3B` | `$77` | `$6E` | 1011 |
| Medium blue | `$33` | `$66` | `$4C` | `$19` | 1100 |
| Light blue  | `$3B` | `$77` | `$6E` | `$5D` | 1101 |
| Aquamarine  | `$77` | `$6E` | `$5D` | `$3B` | 1110 |
| White       | `$7F` | `$7F` | `$7F` | `$7F` | 1111 |

Unlike Hi-Res, DHR has no per-byte palette bit and no adjacency
restrictions — any of the 16 colors may abut any other. Effective color
resolution is 140 colored pixels per line.

If DHR is forced to monochrome (IIgs `$C029` bit 5 = 1, or the equivalent
on IIe), every bit becomes one of 560 black/white pixels with no chroma.

---

## 8. Mixed Mode

When `MIXED` (`$C053`) is on while in any graphics mode, the display is
split:

| Region | Lines | Content |
|--------|-------|---------|
| Top | 0..159 (= 20 char rows) | Active graphics mode |
| Bottom | 160..191 (= 4 char rows) | Text from the same Page 1/Page 2 selection |

The text portion uses the standard text address layout (§3.1) for character
rows 20–23. In DHR the bottom text band is forced to 80-column text (the
only legal combination on IIgs).

---

## 9. Vertical Blanking

Reading `$C019` returns bit 7 = 1 while the beam is **outside** vertical
blanking (i.e. while the display is active) and bit 7 = 0 during VBL. Many
programs poll this bit (or hook the VBL interrupt on the IIgs) to
synchronize page flipping and screen updates with the refresh.

---

## 10. Quick Reference Card

### Memory addresses

| Region | Page 1 | Page 2 | Notes |
|--------|--------|--------|-------|
| Text / Lo-Res, 40-col | `$0400`–`$07FF` | `$0800`–`$0BFF` | Main bank |
| Text, 80-col | `$0400`–`$07FF` (main + aux) | — | Aux fetched first |
| Hi-Res | `$2000`–`$3FFF` | `$4000`–`$5FFF` | Main bank |
| Double Hi-Res | `$2000`–`$3FFF` (main + aux) | — | Aux fetched first |

### Per-line stride

| Mode | Bytes / scan line | Scan lines |
|------|------------------:|-----------:|
| 40-col text | 40 (1 per char row × 8 lines) | 24 char rows × 8 |
| 80-col text | 80 (40 main + 40 aux) | 24 char rows × 8 |
| Lo-Res | 40 (1 per char row × 8 lines) | 24 char rows × 8 |
| Hi-Res | 40 | 192 |
| Double Hi-Res | 80 (40 main + 40 aux) | 192 |

### Pixel/byte packing

| Mode | Pixels / byte | Bits / pixel | Color depth |
|------|--------------:|-------------:|-------------|
| Text  | 7 (from char ROM) | 1 | 1 (mono) |
| Lo-Res | 2 (stacked nibbles) | 4 | 16 |
| Hi-Res | 7 visible + 1 phase | 1 | 6 (incl. 2 blacks/whites) |
| DHR   | 7 visible per byte, 4-bit sliding window | 1 (mono) / 4 (color) | 16 |

### Address formulas

```
40-col text / Lo-Res, char row R, col C:
    addr = $0400 + (R mod 8) * $80 + (R div 8) * $28 + C

Hi-Res, scan line L (0..191), col C (0..39):
    row     = L div 8
    subline = L mod 8
    addr    = $2000
            + (row mod 8) * $80
            + (row div 8) * $28
            + subline * $400
            + C
```

Add `$0400` (text/Lo-Res) or `$2000` (Hi-Res) for Page 2.
