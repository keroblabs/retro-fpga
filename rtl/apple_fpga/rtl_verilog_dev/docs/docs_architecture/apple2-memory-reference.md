# Apple IIe Memory Reference — 128 KB in a 64 KB Address Space

Source: Reconstructed from `apple2_mmu_reference.md`, the
`apple2_mmu_code_review_*.md` archive notes, and the consolidated
`soft-switches-reformatted.md` listing. This document describes the
*official* Apple IIe memory architecture as documented by Apple in the
Apple IIe Technical Reference Manual; it does not cover third-party
extended-memory cards (RamWorks, etc.) or any FPGA / RTL implementation
details.

Companion documents:
[apple2-standard-video-reference.md](apple2-standard-video-reference.md),
[apple2gs-super-hires-reference.md](../apple2gs-super-hires-reference.md).

---

## 1. Overview

The 6502 in the Apple II family has only a 16-bit address bus, so it can
directly see no more than **64 KB** at a time. The Apple IIe (with the
Extended 80-Column / Auxiliary card installed) physically contains
**128 KB** of RAM, organized as two parallel **64 KB banks**:

* **Main bank** — the original Apple II address space.
* **Auxiliary bank** ("aux") — a second 64 KB that mirrors the main
  bank's address layout.

Both banks occupy the *same* CPU addresses (`$0000`–`$FFFF`). Which bank
is actually accessed for any given read or write is decided by a small
set of **soft switches** in the I/O page (`$C000`–`$C0FF`). The Language
Card / built-in equivalent further allows the upper `$D000`–`$FFFF`
region to be backed by RAM instead of ROM, with two selectable 4 KB
banks for `$D000`–`$DFFF`. All together this gives a maximum addressable
configuration of:

```
   64 KB main RAM
+  64 KB auxiliary RAM
+  16 KB system ROM ($C000–$FFFF, parts of which may be hidden by RAM)
─────────────────
  128 KB user RAM, plus ROM
```

Bank selection is **independent for reads and writes**, and the zero
page / stack and the `$C100`–`$CFFF` slot-ROM region have their own
separate switches. The result is a flexible — and famously intricate —
banking model that lets one CPU address denote different physical
storage cells depending on the current switch state.

---

## 2. The Address Space

### 2.1 Per-bank layout

Both the main and auxiliary 64 KB banks share the following layout:

| Range | Size | Standard contents | Notes |
|-------|------|-------------------|-------|
| `$0000`–`$00FF` | 256 B | Zero page | Critical fast-access RAM |
| `$0100`–`$01FF` | 256 B | 6502 stack | |
| `$0200`–`$03FF` | 512 B | Input buffer / system | |
| `$0400`–`$07FF` | 1 KB  | Text / Lo-Res Page 1 | Display buffer |
| `$0800`–`$0BFF` | 1 KB  | Text / Lo-Res Page 2 | Display buffer |
| `$0C00`–`$1FFF` | 5 KB  | General-purpose RAM | |
| `$2000`–`$3FFF` | 8 KB  | Hi-Res Page 1 | Display buffer |
| `$4000`–`$5FFF` | 8 KB  | Hi-Res Page 2 | Display buffer |
| `$6000`–`$BFFF` | 24 KB | General-purpose RAM | |
| `$C000`–`$C0FF` | 256 B | I/O soft switches | Not RAM (see §6) |
| `$C100`–`$CFFF` | 3.75 KB | Slot / internal ROM | Switchable |
| `$D000`–`$DFFF` | 4 KB  | ROM **or** LC RAM (Bank 1 / Bank 2) | |
| `$E000`–`$FFFF` | 8 KB  | ROM **or** LC RAM | |

Auxiliary memory has the same map; in particular the aux bank also has a
zero page, stack, text/Hi-Res buffers, and an aux Language-Card region.

### 2.2 What is in each region by default at power-up

* `$0000`–`$BFFF`: main-bank RAM, both reads and writes go to main RAM.
* `$C000`–`$C0FF`: I/O page (always I/O, never RAM).
* `$C100`–`$CFFF`: slot ROMs (or internal ROM if selected).
* `$D000`–`$FFFF`: system ROM (Monitor, Applesoft).

Auxiliary RAM is present but invisible until enabled via the soft
switches described below.

---

## 3. The Five Banking Soft Switches

The IIe extends the original Apple II soft switches with five
dedicated banking controls in `$C000`–`$C00F`. Each control occupies
two adjacent addresses: writing (or accessing) the **even** address
turns the function **off**; the **odd** address turns it **on**. A
read-only status address in `$C010`–`$C01F` returns the current state
in bit 7.

| Switch | OFF (even) | ON (odd) | Read status | Effect |
|--------|------------|----------|-------------|--------|
| **80STORE** | `$C000` | `$C001` | `$C018` | Routes display-buffer pages to aux via `PAGE2` (see §3.5). |
| **RAMRD** | `$C002` | `$C003` | `$C013` | OFF: CPU reads `$0200`–`$BFFF` from main. ON: from aux. |
| **RAMWRT** | `$C004` | `$C005` | `$C014` | OFF: CPU writes `$0200`–`$BFFF` to main. ON: to aux. |
| **INTCXROM** | `$C006` | `$C007` | `$C015` | OFF: `$C100`–`$CFFF` is slot ROM. ON: internal ROM. |
| **ALTZP** | `$C008` | `$C009` | `$C016` | OFF: zero page, stack and Language Card from main. ON: from aux. |
| **INTC3ROM** | `$C00A` | `$C00B` | `$C017` | OFF: external slot 3 ROM. ON: internal `$C300` ROM (80-col firmware). |

Writes and reads to these addresses are *strobes*: the side-effect (the
bank change) happens just from touching the address; the data value is
ignored. Two further switches in the same range (`$C00C`/`$C00D`,
`$C00E`/`$C00F`) control 80-column hardware and the alternate character
set; they affect the video subsystem rather than memory banking and are
documented in the standard-video reference.

### 3.1 RAMRD and RAMWRT — bulk RAM bank switching

`RAMRD` and `RAMWRT` independently select **main** or **aux** RAM for
the entire region `$0200`–`$BFFF`:

| RAMRD | RAMWRT | CPU reads `$0200–$BFFF` from | CPU writes `$0200–$BFFF` to |
|:-----:|:------:|------------------------------|-----------------------------|
| OFF   | OFF    | Main | Main |
| ON    | OFF    | Aux  | Main |
| OFF   | ON     | Main | Aux  |
| ON    | ON     | Aux  | Aux  |

Notice that read-bank and write-bank are completely independent. This
makes "copy from main to aux" trivial: set `RAMRD=OFF`, `RAMWRT=ON`,
then a simple `LDA addr / STA addr` loop reads from main and writes
the same address in aux.

`RAMRD`/`RAMWRT` do **not** affect:

* the zero page or stack (`$0000`–`$01FF`) — see `ALTZP` (§3.3),
* the I/O page or the `$C100`–`$FFFF` ROM/LC region — see §3.4 and §4,
* the display-buffer regions when `80STORE` is on — see §3.5.

### 3.2 The display-buffer "holes"

The two display-buffer ranges are special because the video controller
reads them every scan line. With `80STORE = OFF`, `RAMRD`/`RAMWRT`
treat them like any other RAM in `$0200`–`$BFFF`. With `80STORE = ON`,
those two ranges are routed by `PAGE2` instead — see §3.5.

The two ranges are:

* `$0400`–`$07FF` — text / Lo-Res Page 1
* `$2000`–`$3FFF` — Hi-Res Page 1

(Page 2, `$0800`–`$0BFF` and `$4000`–`$5FFF`, is *not* affected by
`80STORE`; it always follows `RAMRD`/`RAMWRT`.)

### 3.3 ALTZP — zero page, stack, and Language Card

`ALTZP` swaps three things at once between main and aux:

* **Zero page** `$0000`–`$00FF`
* **6502 stack** `$0100`–`$01FF`
* **Language Card RAM** `$D000`–`$FFFF` (when LC RAM is read or
  write-enabled — see §4)

| ALTZP | Zero page / stack / LC RAM |
|:-----:|----------------------------|
| OFF   | Main bank |
| ON    | Auxiliary bank |

Because `ALTZP` moves the stack, code that toggles it must do so *very*
carefully: any interrupt, JSR, RTS, or PHA between the toggle and the
matching restore would push/pull on a different stack than expected.
The standard idiom is to toggle `ALTZP`, do a short inline sequence
that does not touch the stack, then toggle it back.

### 3.4 INTCXROM and INTC3ROM — `$C100`–`$CFFF` routing

The `$C100`–`$CFFF` block normally contains the seven peripheral-slot
ROMs (`$Cs00`–`$CsFF` for slot *s* ∈ 1..7), each 256 bytes. The IIe
also has an *internal* ROM image covering the same addresses that
provides the on-board firmware (80-column display, mouse, etc.).

| Switch    | OFF (`$C006` / `$C00A`) | ON (`$C007` / `$C00B`) |
|-----------|-------------------------|------------------------|
| `INTCXROM` | All of `$C100`–`$CFFF` from slot ROMs | All of `$C100`–`$CFFF` from internal ROM |
| `INTC3ROM` | `$C300`–`$C3FF` from the slot 3 card | `$C300`–`$C3FF` from internal ROM (80-col firmware) |

`INTC3ROM` only matters when `INTCXROM = OFF`; with `INTCXROM = ON`
the entire range is internal regardless. Code in `$C800`–`$CFFF`
("expansion ROM") is shared by all slots; once a slot ROM is selected
its expansion ROM stays mapped until any access to `$CFFF`
(`CLRROM`), which deselects it.

### 3.5 80STORE — page-flip without changing RAMRD/RAMWRT

`80STORE` is the trickiest of the five and exists specifically to make
80-column text and Double Hi-Res practical.

When `80STORE = ON`, the routing of the two display-buffer ranges is
**no longer** controlled by `RAMRD`/`RAMWRT`. Instead it is controlled
by the existing video page-select switches:

| Range | `PAGE2 = OFF` (`$C054`) | `PAGE2 = ON` (`$C055`) |
|-------|-------------------------|------------------------|
| `$0400`–`$07FF` | Main text Page 1 (CPU read & write) | Aux text Page 1 (CPU read & write) |
| `$2000`–`$3FFF` (only if `HIRES = ON`) | Main Hi-Res Page 1 | Aux Hi-Res Page 1 |

For the 8 KB Hi-Res region this override is enabled only while the
`HIRES` soft switch is also on; otherwise `$2000`–`$3FFF` falls back
to ordinary `RAMRD`/`RAMWRT` routing.

Outside those two ranges `80STORE` has no effect, so the rest of
memory still follows `RAMRD`/`RAMWRT`. This lets a program keep
`RAMRD`/`RAMWRT` pointed at main RAM (so most code, data, and the
stack remain in main) while still being able to write the *aux* half
of the 80-column display by simply toggling `PAGE2`.

When `80STORE = ON`, `PAGE2` no longer performs page flipping for the
video output; it has been "stolen" to drive the bank routing instead.
While `80STORE` is on, the displayed page is implicitly Page 1.

### 3.6 Combined-state matrix for the display buffers

For the `$0400`–`$07FF` text / Lo-Res Page 1 region:

| 80STORE | RAMRD | RAMWRT | PAGE2 | CPU reads from | CPU writes to | Video sources |
|:-------:|:-----:|:------:|:-----:|---------------|---------------|---------------|
| OFF | OFF | OFF | OFF | Main | Main | Page 1 main |
| OFF | OFF | OFF | ON  | Main | Main | Page 2 main |
| OFF | ON  | OFF | —   | Aux  | Main | per `PAGE2` |
| OFF | OFF | ON  | —   | Main | Aux  | per `PAGE2` |
| OFF | ON  | ON  | —   | Aux  | Aux  | per `PAGE2` |
| ON  | —   | —   | OFF | Main | Main | Page 1 main |
| ON  | —   | —   | ON  | Aux  | Aux  | Page 1 aux  |

The same table applies to `$2000`–`$3FFF` when `HIRES = ON`.

---

## 4. The Language Card / Built-in `$D000`–`$FFFF` RAM

The original Language Card peripheral added 16 KB of RAM mapped over
the upper ROM area; the IIe builds the equivalent into the
motherboard. This RAM lives at `$D000`–`$FFFF` and provides:

* `$D000`–`$DFFF` — **two** selectable 4 KB banks ("LC Bank 1",
  "LC Bank 2") that share the same address window.
* `$E000`–`$FFFF` — a single 8 KB bank shared by both LC selections.

`ALTZP` (§3.3) selects whether the LC RAM that the CPU sees lives in
the main or aux 64 KB. So with the aux card installed there are
actually two complete LC images — main and aux — for an additional
2 × 16 KB = 32 KB of upper RAM beyond the 12 KB ROM.

### 4.1 The 16 control addresses (`$C080`–`$C08F`)

The LC is controlled by the addresses `$C080`–`$C08F`. There is no
data byte involved; the choice of address encodes everything. Each
access tells the LC three things:

* **Bank**: 1 or 2 (selects which 4 KB lives at `$D000`–`$DFFF`).
* **Read source**: ROM or RAM at `$D000`–`$FFFF`.
* **Write enable**: whether writes to `$D000`–`$FFFF` go to the LC RAM
  or are discarded.

The 16 addresses cover all combinations:

| Address | Bank | Reads from | Writes to | Notes |
|---------|:----:|------------|-----------|-------|
| `$C080` | 2 | RAM | (none — write-protect) | |
| `$C081` | 2 | ROM | RAM (after two consecutive reads) | "Pre-write" arming |
| `$C082` | 2 | ROM | (none — write-protect) | |
| `$C083` | 2 | RAM | RAM (after two consecutive reads) | |
| `$C084` | 2 | RAM | (none — write-protect) | Mirror of `$C080` |
| `$C085` | 2 | ROM | RAM (after two consecutive reads) | Mirror of `$C081` |
| `$C086` | 2 | ROM | (none — write-protect) | Mirror of `$C082` |
| `$C087` | 2 | RAM | RAM (after two consecutive reads) | Mirror of `$C083` |
| `$C088` | 1 | RAM | (none — write-protect) | |
| `$C089` | 1 | ROM | RAM (after two consecutive reads) | |
| `$C08A` | 1 | ROM | (none — write-protect) | |
| `$C08B` | 1 | RAM | RAM (after two consecutive reads) | |
| `$C08C` | 1 | RAM | (none — write-protect) | Mirror of `$C088` |
| `$C08D` | 1 | ROM | RAM (after two consecutive reads) | Mirror of `$C089` |
| `$C08E` | 1 | ROM | (none — write-protect) | Mirror of `$C08A` |
| `$C08F` | 1 | RAM | RAM (after two consecutive reads) | Mirror of `$C08B` |

Address-bit decoding: bit 3 selects the bank (`0` = Bank 2, `1` =
Bank 1); bits 1–0 encode read/write mode; bit 2 is a "don't care"
mirror. Bank 1 vs Bank 2 only changes what is seen through the
`$D000`–`$DFFF` window; `$E000`–`$FFFF` always uses the same 8 KB
either way.

### 4.2 The "two-access" write-enable rule

To prevent a single stray store from corrupting LC RAM, write-enable
is **armed by two consecutive read-only accesses** to the same
write-enable address (e.g. `LDA $C081` twice). The first read merely
arms the latch; the second read commits it and turns writes on. Any
intervening *write* to `$C08x`, or any access to a different `$C08x`
address, resets the arm and writes remain disabled.

Reading the ROM (any access that selects ROM-read mode, e.g. `$C082`
or `$C08A`) clears the write-enable as a side effect.

### 4.3 Reading status

Two read-only addresses report current LC state in bit 7:

| Address | Bit 7 = 1 means |
|---------|-----------------|
| `$C011` | LC Bank 2 is currently selected at `$D000`–`$DFFF` |
| `$C012` | LC RAM (not ROM) is the read source for `$D000`–`$FFFF` |

---

## 5. Putting It All Together — Effective CPU View

For any CPU address the actual storage seen is determined by the
following decision tree (read path; write path is analogous with
`RAMWRT` substituted for `RAMRD` and the LC write rules instead of
LC read source):

```
addr in $0000..$01FF       → ALTZP ? aux ZP/stack : main ZP/stack
addr in $0200..$03FF       → RAMRD ? aux : main
addr in $0400..$07FF       → if 80STORE: PAGE2 ? aux : main
                              else      : RAMRD ? aux : main
addr in $0800..$1FFF       → RAMRD ? aux : main
addr in $2000..$3FFF       → if 80STORE & HIRES: PAGE2 ? aux : main
                              else              : RAMRD ? aux : main
addr in $4000..$BFFF       → RAMRD ? aux : main
addr in $C000..$C0FF       → I/O page (always I/O)
addr in $C100..$C2FF
       and $C400..$CFFF    → INTCXROM ? internal ROM : slot ROM
addr in $C300..$C3FF       → INTCXROM | INTC3ROM ? internal ROM : slot 3 ROM
addr in $D000..$DFFF       → LC-read = RAM ?
                                (ALTZP ? aux : main)·(LC bank 1 or 2)
                              : ROM
addr in $E000..$FFFF       → LC-read = RAM ?
                                (ALTZP ? aux : main) LC RAM
                              : ROM
```

Each of `RAMRD`, `RAMWRT`, `ALTZP`, `80STORE`, `INTCXROM`, `INTC3ROM`,
`PAGE2`, `HIRES`, and the LC mode is independently observable through
the status reads in `$C010`–`$C01F`.

---

## 6. The I/O Page (`$C000`–`$C0FF`)

`$C000`–`$C0FF` is **never** RAM. Every byte in this page is a hardware
register or soft switch; it cannot be banked away or shadowed. It is
divided roughly as:

| Range | Purpose |
|-------|---------|
| `$C000`–`$C00F` | Mode-control strobes (banking, video, character set, keyboard data) |
| `$C010`–`$C01F` | Status reads (bit 7 returns state) |
| `$C020`–`$C04F` | Audio, paddle, video registers (varies by model) |
| `$C050`–`$C05F` | Display-mode strobes (TEXT/MIXED/PAGE2/HIRES, AN0–AN3) |
| `$C060`–`$C06F` | Pushbuttons, paddle status |
| `$C070`–`$C07F` | Paddle trigger, ROM jump table, model-specific |
| `$C080`–`$C08F` | Language Card controls (§4) |
| `$C090`–`$C0FF` | Per-slot device I/O (slot *s* uses `$C0s0`–`$C0sF`) |

Strobe addresses act on access regardless of the data bus value;
status addresses return the requested bit and leave their state
unchanged.

---

## 7. Programming Notes and Pitfalls

1. **Stack discipline.** Toggling `ALTZP` swaps the stack. Never
   leave `ALTZP` toggled across a `JSR`, `RTS`, `PHA`, `PLA`, or any
   instruction that may take an interrupt without explicit handling.

2. **Symmetric reads / writes.** `RAMRD` and `RAMWRT` are independent.
   The main-to-aux and aux-to-main copy loops are simply
   `LDA addr; STA addr` after setting one switch on and the other off.

3. **80STORE steals PAGE2.** While `80STORE` is on, `PAGE2` no longer
   selects the displayed page; it controls bank routing for the
   display buffers. Re-enable normal page flipping by clearing
   `80STORE` first.

4. **Two-step LC write enable.** Always use *two* consecutive reads to
   `$C081`/`$C083`/`$C085`/`$C087` (or the Bank 1 equivalents) before
   storing into LC RAM. Indexed addressing modes that cause two
   accesses can satisfy this in one instruction; simple `LDA $C081`
   twice is the portable idiom.

5. **`CFFF` clears expansion ROM.** Touching `$CFFF` deselects any
   currently-mapped slot-`$C800` expansion ROM. Some firmware
   accidentally relies on this; library routines that walk the I/O
   page must avoid this address unless the side-effect is wanted.

6. **Status bits are independent of the strobes.** `$C013`/`$C014`
   etc. report what `RAMRD`/`RAMWRT` are *currently* set to; they
   do not change state. Reading them is safe inside time-critical
   loops.

7. **80-column firmware.** When `INTCXROM = OFF`, set `INTC3ROM = ON`
   to expose the on-board 80-column firmware at `$C300`–`$C3FF`
   without disturbing the other slots.

8. **Power-on default.** All five banking switches and `INTC3ROM`
   reset to OFF; `LCBANK` defaults to Bank 1 / read-from-ROM /
   write-disabled. The system therefore boots looking exactly like a
   plain Apple II+ until firmware enables the IIe-specific features.

---

## 8. Quick Reference

### 8.1 Bank-control soft switches

| Function | Off | On | Status (bit 7) |
|----------|----:|---:|----------------|
| 80-column store | `$C000` | `$C001` | `$C018` |
| Aux RAM read | `$C002` | `$C003` | `$C013` |
| Aux RAM write | `$C004` | `$C005` | `$C014` |
| Internal Cx ROM | `$C006` | `$C007` | `$C015` |
| Aux zero page / stack / LC | `$C008` | `$C009` | `$C016` |
| Internal C3 ROM (80-col fw) | `$C00A` | `$C00B` | `$C017` |

### 8.2 Region routing (read path)

| Range | Selector |
|-------|----------|
| `$0000`–`$01FF` | `ALTZP` |
| `$0200`–`$03FF`, `$0800`–`$1FFF`, `$4000`–`$BFFF` | `RAMRD` |
| `$0400`–`$07FF` | `80STORE` ? `PAGE2` : `RAMRD` |
| `$2000`–`$3FFF` | (`80STORE` & `HIRES`) ? `PAGE2` : `RAMRD` |
| `$C100`–`$CFFF` | `INTCXROM` (and `INTC3ROM` for `$C3xx`) |
| `$D000`–`$FFFF` | LC mode (ROM/RAM) × `ALTZP` × LC bank |

### 8.3 Language Card mode by control address

| Address | Read | Write | Bank |
|---------|------|-------|:----:|
| `$C080`/`$C084` | ROM | RAM | 2 |
| `$C081`/`$C085` | ROM | RAM after two consecutive reads | 2 |
| `$C082`/`$C086` | ROM | (none) | 2 |
| `$C083`/`$C087` | RAM | RAM after two consecutive reads | 2 |
| `$C088`/`$C08C` | ROM | RAM | 1 |
| `$C089`/`$C08D` | ROM | RAM after two consecutive reads | 1 |
| `$C08A`/`$C08E` | ROM | (none) | 1 |
| `$C08B`/`$C08F` | RAM | RAM after two consecutive reads | 1 |

### 8.4 Capacity summary

| Resource | Size |
|----------|-----:|
| Main RAM `$0000`–`$BFFF` | 48 KB |
| Aux RAM  `$0000`–`$BFFF` | 48 KB |
| Main LC RAM `$D000`–`$FFFF` (Bank 1 + Bank 2 4 KB + shared 8 KB) | 16 KB |
| Aux LC RAM  `$D000`–`$FFFF` (Bank 1 + Bank 2 4 KB + shared 8 KB) | 16 KB |
| System ROM `$C100`–`$FFFF` | 16 KB |
| **Total user RAM** | **128 KB** |
