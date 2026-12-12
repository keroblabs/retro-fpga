# Apple II / IIGS Soft-Switch Controller — RTL Design Document

**Target RTL file:** `rtl/softswitch.v`
**Archive baseline:** [rtl_archive/softswitch.v](../../rtl_archive/softswitch.v)
**Scope:** Soft-switch register file — the single module that latches, decodes,
and reports the state of every Apple IIe and IIGS-extended soft switch
accessible in the I/O page `$C000`–`$C0FF`.
**Out of scope:** Memory-address translation (uses `SW_*` outputs — see
[apple2_memory_design.md](apple2_memory_design.md)), video pixel generation
(uses `SW_*` outputs — see [apple2_video_design.md](apple2_video_design.md)),
CPU core, SDRAM PHY, keyboard controller, peripheral slot devices.

**Sources:**
- [soft-switches-reformatted.md](../docs_architecture/soft-switches-reformatted.md) — IIGS soft-switch master listing
- [apple2-memory-reference.md](../docs_architecture/apple2-memory-reference.md) — IIe banking rules and LC state machine
- [apple2-standard-video-reference.md](../docs_architecture/apple2-standard-video-reference.md) — video mode switches
- [apple2gs-super-hires-reference.md](../docs_architecture/apple2gs-super-hires-reference.md) — NEWVIDEO, SCB, SHADOW
- [apple2_memory_design.md](apple2_memory_design.md) — consumer of SW_* signals
- [apple2_video_design.md](apple2_video_design.md) — consumer of SW_* signals
- Apple IIe Technical Reference Manual
- Apple IIGS Hardware Reference (Chapter 4)

---

## 1. Overview

`softswitch` is a **register file plus address decoder** that sits on the
CPU bus and reacts to accesses in the I/O page `$C000`–`$C0FF`. It has no
knowledge of SDRAM, video DMA, or address translation; it merely captures the
current configuration state and exports it as a flat set of `SW_*` outputs
consumed by other modules.

Its responsibilities are:

1. **Latch state** from CPU accesses — either strobe-style (the act of
   touching the address sets/clears a flag, data bus ignored) or
   write-register-style (the data byte determines the new value).
2. **Report status** on CPU reads — most status reads return a single boolean
   in bit 7; a few return packed multi-bit registers.
3. **Implement the Language Card two-access arming rule** — the only piece
   of sequencing logic in the module.
4. **Export stable `SW_*` outputs** to `apple2_memory` (MMU) and
   `apple2_video` (video generator).

The module does **not** generate any SDRAM accesses or video timing; it is a
pure CPU-facing register block.

---

## 2. Design Goals and Non-Goals

### Goals

- Bit-exact Apple IIe + IIGS soft-switch behaviour for every address the
  archive baseline handles, plus identified extensions (NEWVIDEO, TBCOLOR,
  MONOCOLOR, VGCINT, SCANINT — see §13).
- Clean read-back: every status read returns the documented bit 7 polarity
  and, for packed registers, the full byte.
- Correct Language Card two-access write-enable arming (see §8).
- `verilator --lint-only -Wall` clean.
- No combinational loops; all outputs are registered (one-clock latency from
  CPU strobe to `SW_*` change is acceptable and matches real hardware).
- Power-on reset state matches Apple IIe power-on defaults (§10).

### Non-Goals

- Keyboard scan, ADB, or any input-device decode (`$C000` KBD read, `$C010`
  strobe clear, `$C024`–`$C027`). These are owned by a separate keyboard /
  input controller module; `softswitch` passes through only the read mux
  byte for the few addresses it shares.
- Speaker strobe (`$C030`), disk control (`$C031`), Ensoniq sound
  (`$C03C`–`$C03F`), SCC (`$C038`–`$C03B`), clock (`$C033`–`$C034`),
  paddle (`$C064`–`$C067`, `$C070`), pushbuttons (`$C060`–`$C063`). These
  are handled by dedicated peripheral modules.
- Slot-device I/O (`$C090`–`$C0FF`). Directly routed to per-slot logic,
  not decoded here.
- DMA register (`$C037`). Not implemented in the initial design.
- I/O-space remap via SHADOW bit 6. Deferred (see memory design doc §7.9).

---

## 3. Top-Level Port Contract

```
module softswitch (
    input  wire        clk,             // System clock (100.7 MHz)
    input  wire        reset_n,         // Active-low synchronous-deassert reset

    // ──────── CPU Bus Interface ────────
    input  wire [7:0]  cpu_addr,        // Low 8 bits of CPU address ($C0xx offset)
    input  wire [7:0]  cpu_din,         // CPU write data
    output reg  [7:0]  cpu_dout,        // CPU read data
    input  wire        cpu_rw,          // 1 = read, 0 = write
    input  wire        cpu_phi,         // CPU clock enable (one pulse per bus cycle)

    // ──────── MMU Qualification ────────
    input  wire        mem_dev_io,      // I/O page access qualifier ($C000–$C0FF,
                                        //   bank $00, cpu_phi active) from MMU

    // ──────── External Inputs ────────
    input  wire        v_blanking,      // Vertical blanking (active-high), from video

    // ──────── Bus Select ────────
    output wire        softsw_bus_cs,   // Active-high: this module owns the data bus

    // ──────── Memory-Banking Outputs ────────
    output wire        SW_80STORE,
    output wire        SW_RAMRD,
    output wire        SW_RAMWRT,
    output wire        SW_INTCXROM,
    output wire        SW_ALTZP,
    output wire        SW_INTC3ROM,

    // ──────── Video-Mode Outputs ────────
    output wire        SW_80COL,        // 80-column store / display
    output wire        SW_ALTCHARSET,   // Alternate character set
    output wire        SW_TEXT,
    output wire        SW_MIXED,
    output wire        SW_PAGE2,
    output wire        SW_HIRES,
    output wire        SW_AN0,
    output wire        SW_AN1,
    output wire        SW_AN2,
    output wire        SW_DHIRES,       // AN3 inverted — DHIRES enable

    // ──────── IIGS Video Extensions ────────
    output wire        SW_SHR_EN,       // NEWVIDEO bit 7 — SHR master enable
    output wire        SW_SHR_MONO,     // NEWVIDEO bit 5 — DHR monochrome
    output wire        SW_MONOCOLOR,    // $C021 bit 7 — mono/color
    output wire [7:0]  SW_TBCOLOR,      // $C022 — text fg [7:4] / bg [3:0]

    // ──────── System Control ────────
    output wire        SW_BOOTROM,      // Bootloader overlay active
    output wire        SW_ROMWRT,       // ROM-region write enable
    output wire        SW_CPU_SPEED,    // CYAREG bit 7: 0=slow, 1=fast

    // ──────── Extended Bank Select ────────
    output wire [3:0]  SW_BANK_SEL,     // $C073, 4-bit (16 banks)

    // ──────── Language Card ────────
    output wire        SW_LCRAM,        // LC RAM read-enabled at $D000–$FFFF
    output wire        SW_LCBNK2,       // LC Bank 2 selected for $D000–$DFFF
    output wire        SW_LCWRT,        // LC RAM write-enabled
    output wire        SW_LC_PREWRITE,  // Prewrite armed (diagnostic)

    // ──────── Shadow ────────
    output wire [6:0]  SW_SHADOW        // SHADOW register ($C035) bits [6:0]
);
```

### 3.1 Clock and reset

- **`clk`** — 100.7 MHz system clock. All flip-flops use `posedge clk`.
- **`reset_n`** — active-low, synchronous-deassert. Clears all registers to
  power-on defaults (§10).

### 3.2 CPU bus qualification

`mem_dev_io` is asserted by the MMU when the CPU address is in bank `$00`,
range `$C000`–`$C0FF`, and `cpu_phi` is active. All address decoding inside
`softswitch` is qualified by `mem_dev_io` — without it, no register is read
or written. This prevents phantom writes when `cpu_addr` carries stale
residue from a non-I/O cycle.

### 3.3 `cpu_phi` gating

All state updates occur inside an `if (cpu_phi)` block so that each
bus cycle produces at most one register write or strobe, regardless of how
many `clk` edges occur during the cycle. This is critical for the Language
Card two-access rule (§8): each bus cycle counts as exactly one access.

### 3.4 `softsw_bus_cs`

When asserted, the top-level bus mux drives `cpu_dout` from this module
(instead of SDRAM, ROM, or other peripherals). It is the OR of all
address-decode terms for addresses that this module responds to.

---

## 4. Address Map — Complete Decode Table

The following table lists every address decoded by `softswitch`, the access
type (strobe vs. register write vs. read-only), and the register affected.
Addresses not in this table are not decoded by this module and are passed
through to peripheral modules or ignored.

### 4.1 Strobe Switches (`$C000`–`$C00F`)

These are **strobe** accesses: the act of touching the address (read or write)
changes state. The data bus value is irrelevant. Even addresses = OFF (clear),
odd addresses = ON (set).

| Address | Symbol       | Action                                          | Register   |
|---------|--------------|-------------------------------------------------|------------|
| `$C000` | CLR80COL     | Strobe: `80STORE ← 0`                           | `ss_80store` |
| `$C001` | SET80COL     | Strobe: `80STORE ← 1`                           | `ss_80store` |
| `$C002` | RDMAINRAM    | Strobe: `RAMRD ← 0`                             | `ss_ramrd` |
| `$C003` | RDCARDRAM    | Strobe: `RAMRD ← 1`                             | `ss_ramrd` |
| `$C004` | WRMAINRAM    | Strobe: `RAMWRT ← 0`                            | `ss_ramwrt` |
| `$C005` | WRCARDRAM    | Strobe: `RAMWRT ← 1`                            | `ss_ramwrt` |
| `$C006` | SETSLOTCXROM | Strobe: `INTCXROM ← 0`                          | `ss_intcxrom` |
| `$C007` | SETINTCXROM  | Strobe: `INTCXROM ← 1`                          | `ss_intcxrom` |
| `$C008` | SETSTDZP     | Strobe: `ALTZP ← 0`                             | `ss_altzp` |
| `$C009` | SETALTZP     | Strobe: `ALTZP ← 1`                             | `ss_altzp` |
| `$C00A` | SETINTC3ROM  | Strobe: `INTC3ROM ← 0` (use external slot 3 ROM)| `ss_intc3rom` |
| `$C00B` | SETSLOTC3ROM | Strobe: `INTC3ROM ← 1` (use internal C3 ROM)    | `ss_intc3rom` |
| `$C00C` | CLR80VID     | Strobe: `80COL ← 0` (40-col display)            | `ss_80col` |
| `$C00D` | SET80VID     | Strobe: `80COL ← 1` (80-col display)            | `ss_80col` |
| `$C00E` | CLRALTCHAR   | Strobe: `ALTCHARSET ← 0` (normal character set) | `ss_altcharset` |
| `$C00F` | SETALTCHAR   | Strobe: `ALTCHARSET ← 1` (alternate char set)   | `ss_altcharset` |

**Key design detail**: `$C000` is shared with the keyboard data register
(KBD). When the CPU **reads** `$C000`, the keyboard controller returns the
latched key byte; `softswitch` does **not** act on reads to `$C000`. When
the CPU **writes** to `$C000`, the `CLR80COL` strobe fires (clearing
`80STORE`). This module therefore only handles `$C000` on the write path.
The bus mux selects the keyboard module's data for reads from `$C000`.

### 4.2 Status Reads (`$C010`–`$C01F`)

Read-only. Return the specified switch state in **bit 7**; bits 6–0 are zero
(except `$C019` which reflects VBL). These reads do **not** modify any state.

| Address | Symbol      | Bit 7 = 1 means                | Source register |
|---------|-------------|----------------------------------|-----------------|
| `$C011` | RDLCBNK2    | LC Bank 2 selected at `$D000`    | `ss_lcbnk2` |
| `$C012` | RDLCRAM     | LC RAM read-enabled              | `ss_lcram` |
| `$C013` | RDRAMRD     | Aux RAM read selected            | `ss_ramrd` |
| `$C014` | RDRAMWRT    | Aux RAM write selected           | `ss_ramwrt` |
| `$C015` | RDCXROM     | Internal Cx ROM selected         | `ss_intcxrom` |
| `$C016` | RDALTZP     | Alt zero page / stack selected   | `ss_altzp` |
| `$C017` | RDC3ROM     | Internal C3 ROM selected         | `ss_intc3rom` |
| `$C018` | RD80COL     | 80-column store enabled          | `ss_80store` |
| `$C019` | RDVBLBAR    | **Not** in vertical blanking     | `~v_blanking` (external input) |
| `$C01A` | RDTEXT      | Text mode active                 | `ss_text` |
| `$C01B` | RDMIX       | Mixed mode active                | `ss_mixed` |
| `$C01C` | RDPAGE2     | Page 2 selected                  | `ss_page2` |
| `$C01D` | RDHIRES     | Hi-Res selected                  | `ss_hires` |
| `$C01E` | RDALTCHAR   | Alternate char set active        | `ss_altcharset` |
| `$C01F` | RD80VID     | 80-column hardware active        | `ss_80col` |

**Note on `$C010` (KBDSTRB):** Reading `$C010` clears the keyboard strobe
(key-ready flag). This is handled by the keyboard controller module, not
`softswitch`. The `softswitch` module does not decode `$C010`.

**Note on `$C019` polarity:** The Apple IIe convention is bit 7 = 1 when the
display is **active** (not blanking). The `v_blanking` input is active-high
during blanking, so the status read returns `{~v_blanking, 7'b0}`.

### 4.3 IIGS Registers — Write-Register Style

These addresses use the CPU data byte (`cpu_din`) to set register contents.
Reads return the current register value.

| Address | Symbol     | R/W    | Bit Layout                              | Register |
|---------|------------|--------|-----------------------------------------|----------|
| `$C021` | MONOCOLOR  | R/W    | `[7]` = mono(1)/color(0), `[6:0]` = 0  | `ss_monocolor` |
| `$C022` | TBCOLOR    | R/W    | `[7:4]` = text fg, `[3:0]` = background | `ss_tbcolor[7:0]` |
| `$C029` | NEWVIDEO   | R/W    | See §5                                  | `ss_newvideo[7:0]` |
| `$C035` | SHADOW     | R/W    | `[6:0]` = shadow inhibit bits           | `ss_shadow[6:0]` |
| `$C036` | CYAREG     | R/W    | `[7]` = CPU speed (0=slow, 1=fast)      | `ss_cpu_speed` |

### 4.4 Video Mode Strobes (`$C050`–`$C05F`)

Like the `$C00x` strobes, any access (read or write) toggles the state.
Even = OFF / clear, odd = ON / set.

| Address | Symbol   | Action                               | Register |
|---------|----------|--------------------------------------|----------|
| `$C050` | TXTCLR   | Strobe: `TEXT ← 0` (graphics mode)   | `ss_text` |
| `$C051` | TXTSET   | Strobe: `TEXT ← 1` (text mode)       | `ss_text` |
| `$C052` | MIXCLR   | Strobe: `MIXED ← 0` (full screen)    | `ss_mixed` |
| `$C053` | MIXSET   | Strobe: `MIXED ← 1` (mixed mode)     | `ss_mixed` |
| `$C054` | TXTPAGE1 | Strobe: `PAGE2 ← 0` (page 1)        | `ss_page2` |
| `$C055` | TXTPAGE2 | Strobe: `PAGE2 ← 1` (page 2)        | `ss_page2` |
| `$C056` | LORES    | Strobe: `HIRES ← 0` (lo-res)        | `ss_hires` |
| `$C057` | HIRES    | Strobe: `HIRES ← 1` (hi-res)        | `ss_hires` |
| `$C058` | SETAN0   | Strobe: `AN0 ← 0`                   | `ss_an0` |
| `$C059` | CLRAN0   | Strobe: `AN0 ← 1`                   | `ss_an0` |
| `$C05A` | SETAN1   | Strobe: `AN1 ← 0`                   | `ss_an1` |
| `$C05B` | CLRAN1   | Strobe: `AN1 ← 1`                   | `ss_an1` |
| `$C05C` | SETAN2   | Strobe: `AN2 ← 0`                   | `ss_an2` |
| `$C05D` | CLRAN2   | Strobe: `AN2 ← 1`                   | `ss_an2` |
| `$C05E` | SETAN3   | Strobe: `DHIRES ← 1` (AN3 OFF → DHIRES on) | `ss_dhires` |
| `$C05F` | CLRAN3   | Strobe: `DHIRES ← 0` (AN3 ON → DHIRES off) | `ss_dhires` |

**Annunciator naming inversion:** The Apple II documentation names `$C058` as
"SETAN0" (set annunciator 0), but on the hardware the annunciator output goes
**low** — the name means "set the address line", which is active-low. In this
design the register value follows the address parity: even address = 0, odd = 1.
Downstream logic in the video generator interprets the value correctly.

**AN3 / DHIRES polarity:** `$C05E` (SETAN3) **clears** AN3, which **enables**
Double Hi-Res. `$C05F` (CLRAN3) **sets** AN3, which **disables** DHIRES. The
archive RTL captures this inversion: `$C05E` sets `ss_dhires = 1` and `$C05F`
sets `ss_dhires = 0`. The `SW_DHIRES` output is active-high = DHIRES enabled.

### 4.5 System Control (`$C04E`–`$C04F`)

Write-register style. Bit 7 of `cpu_din` determines the new value.

| Address | Symbol  | Bit 7 = 1 means             | Register |
|---------|---------|-----------------------------|----------|
| `$C04E` | ROMWRT  | Enable writes to ROM region  | `ss_romwrt` |
| `$C04F` | BOOTROM | Enable bootloader overlay    | `ss_bootrom` |

Read-back returns bit 7 in the standard status format.

### 4.6 Composite State Register (`$C068`)

Read-only. Returns a packed summary of multiple switch states in a single byte.

| Bit | Source     | Meaning                          |
|-----|-----------|----------------------------------|
| 7   | `ss_altzp`     | Alt zero page active        |
| 6   | `ss_page2`     | Page 2 selected             |
| 5   | `ss_ramrd`     | Aux RAM read active         |
| 4   | `ss_ramwrt`    | Aux RAM write active        |
| 3   | `~ss_lcram`    | RDROM — LC reads ROM (1) vs RAM (0) |
| 2   | `ss_lcbnk2`    | LC Bank 2 selected          |
| 1   | `0`            | ROMBANK (unused, always 0)  |
| 0   | `ss_intcxrom`  | Internal Cx ROM selected    |

> **Note (IIGS hardware layout):** bit 3 is `RDROM` (the *inverse* of
> `ss_lcram`) and bit 2 is `LCBNK2`. Earlier revisions of this doc and
> the RTL swapped bits 3/2 and used the non-inverted `ss_lcram`; both
> were corrected to match the Apple IIGS `$C068` definition.

### 4.7 Extended Bank Select (`$C073`)

Write-only register (reads back current value). Sets the auxiliary bank
number for the `BANK_SEL` mechanism described in the memory design doc §7.7.

| Bits  | Function                                      |
|-------|-----------------------------------------------|
| `[3:0]` | Bank number (0–15, RamWorks-compatible)     |
| `[7:4]` | Ignored on write; read as 0                 |

### 4.8 Language Card Controls (`$C080`–`$C08F`)

See §8 for full decode and state machine description.

---

## 5. NEWVIDEO Register (`$C029`) — Detailed Bit Layout

The NEWVIDEO register is the master enable for IIgs-specific video features.
It is a read/write register at `$C029`.

| Bit | Name           | Function                                     |
|----:|----------------|----------------------------------------------|
| 7   | SHR_EN         | `0` = legacy Apple IIe video (Mega II path); `1` = Super Hi-Res enabled (all legacy modes disabled) |
| 6   | LINEARIZE      | `0` = standard 128K Apple IIe memory map; `1` = linearized SHR buffer. When bit 7 = 1 this is forced internally. |
| 5   | DHR_MONO       | `0` = Double Hi-Res in 16 colors; `1` = Double Hi-Res in monochrome (560×192) |
| 4–1 | —              | Reserved; preserve on write, read as 0       |
| 0   | BANK_LATCH     | `0` = enable 17th-address-bit bank select; `1` = ignore |

**Read-modify-write requirement:** Software must RMW this register to avoid
corrupting reserved bits. The `softswitch` implementation stores the full byte
and reads it back verbatim.

Outputs derived from NEWVIDEO:
- `SW_SHR_EN    = ss_newvideo[7]`
- `SW_SHR_MONO  = ss_newvideo[5]`

The memory controller consumes `SW_SHR_EN` to switch between legacy and SHR
video DMA addressing. The video generator consumes both `SW_SHR_EN` and
`SW_SHR_MONO` for pixel rendering.

---

## 6. Functional Groups — Interaction with Consumers

The `SW_*` outputs split into three logical groups consumed by different
modules.

### 6.1 Memory-banking switches → `apple2_memory`

These control which physical RAM bank the CPU sees at each address range:

| Switch         | Memory controller use                                        |
|----------------|--------------------------------------------------------------|
| `SW_80STORE`   | Overrides RAMRD/RAMWRT routing for display buffer regions    |
| `SW_RAMRD`     | Selects main vs aux for CPU reads in `$0200`–`$BFFF`        |
| `SW_RAMWRT`    | Selects main vs aux for CPU writes in `$0200`–`$BFFF`       |
| `SW_ALTZP`     | Selects main vs aux for ZP, stack, and LC RAM                |
| `SW_INTCXROM`  | Routes `$C100`–`$CFFF` to internal or slot ROM              |
| `SW_INTC3ROM`  | Routes `$C300`–`$C3FF` to internal or slot 3 ROM            |
| `SW_PAGE2`     | When `80STORE=1`: selects main vs aux for display buffers; when `80STORE=0`: page select for video |
| `SW_HIRES`     | Extends `80STORE` override to `$2000`–`$3FFF`               |
| `SW_LCRAM`     | LC read source: RAM vs ROM at `$D000`–`$FFFF`               |
| `SW_LCBNK2`    | LC `$D000`–`$DFFF` window: Bank 1 vs Bank 2                 |
| `SW_LCWRT`     | LC write enable at `$D000`–`$FFFF`                          |
| `SW_BOOTROM`   | Overlay boot ROM at `$F0xxxx`–`$FFxxxx`                     |
| `SW_ROMWRT`    | Enable SDRAM writes to ROM region                            |
| `SW_BANK_SEL`  | Redirect bank `$01` accesses to a different physical bank    |
| `SW_SHADOW`    | Controls video DMA source (shadow from `$00/$01` vs `$E0/$E1`) |

**Combined-state decision tree** (reproduced from the memory reference for
clarity, using the switch names as exported by `softswitch`):

```
addr in $0000..$01FF       → SW_ALTZP ? aux : main
addr in $0200..$03FF       → SW_RAMRD/SW_RAMWRT ? aux : main
addr in $0400..$07FF       → SW_80STORE ? SW_PAGE2 : SW_RAMRD/SW_RAMWRT
addr in $0800..$1FFF       → SW_RAMRD/SW_RAMWRT ? aux : main
addr in $2000..$3FFF       → (SW_80STORE & SW_HIRES) ? SW_PAGE2 : SW_RAMRD/SW_RAMWRT
addr in $4000..$BFFF       → SW_RAMRD/SW_RAMWRT ? aux : main
addr in $C000..$C0FF       → I/O page (always I/O)
addr in $C100..$C2FF,
       $C400..$CFFF        → SW_INTCXROM ? internal ROM : slot ROM
addr in $C300..$C3FF       → (SW_INTCXROM | SW_INTC3ROM) ? internal ROM : slot 3 ROM
addr in $D000..$DFFF       → SW_LCRAM ? (SW_ALTZP ? aux : main) [LC bank per SW_LCBNK2] : ROM
addr in $E000..$FFFF       → SW_LCRAM ? (SW_ALTZP ? aux : main) LC RAM : ROM
```

### 6.2 Video-mode switches → `apple2_video`

These control what the video generator displays:

| Switch           | Video generator use                                         |
|------------------|-------------------------------------------------------------|
| `SW_TEXT`        | Text mode master enable (overrides graphics)                |
| `SW_MIXED`      | Replace bottom 4 char rows with text in graphics modes      |
| `SW_HIRES`      | Hi-Res vs Lo-Res graphics selection                         |
| `SW_PAGE2`      | When `80STORE=0`: display page 1 vs page 2                  |
| `SW_80COL`      | 80-column display (80-col text, medium-res, DHIRES enable)  |
| `SW_ALTCHARSET`  | Primary vs alternate (MouseText) character set             |
| `SW_DHIRES`     | Double Hi-Res enable (requires `SW_HIRES` and `SW_80COL`)   |
| `SW_AN0..AN2`   | Annunciator outputs (game paddle / peripheral use)          |
| `SW_SHR_EN`     | Super Hi-Res master enable (disables all legacy modes)      |
| `SW_SHR_MONO`   | DHR monochrome mode                                         |
| `SW_MONOCOLOR`  | Global mono/color switch                                    |
| `SW_TBCOLOR`    | Text foreground and background colours (IIgs only)          |

**Video mode precedence** (from the video reference):

```
if SW_SHR_EN:
    → Super Hi-Res (all legacy modes ignored)
elif SW_TEXT:
    → Text (40-col if !SW_80COL, 80-col if SW_80COL)
elif SW_HIRES:
    if SW_80COL && SW_DHIRES:
        → Double Hi-Res (16-colour or mono per SW_SHR_MONO)
    else:
        → Hi-Res (NTSC artifact colour)
else:  // Lo-Res
    if SW_80COL && SW_DHIRES:
        → Medium-Res (80-col Lo-Res, undocumented on some models)
    else:
        → Lo-Res (40×48 blocks)

if !SW_TEXT && SW_MIXED:
    → Bottom 4 rows = text (40- or 80-col per SW_80COL)
```

### 6.3 System-control switches → top-level / clock

| Switch         | Use                                        |
|----------------|--------------------------------------------|
| `SW_CPU_SPEED` | Clock generator: 0 = 1.023 MHz, 1 = 2.8 MHz (or fast mode) |
| `SW_BOOTROM`   | Memory controller: overlay boot ROM        |
| `SW_ROMWRT`    | Memory controller: ROM-region write enable  |

---

## 7. Address Decode Logic

All address decoding is qualified by `mem_dev_io` — the MMU asserts this
only when the CPU accesses bank `$00`, `$C0xx`, during an active `cpu_phi`.

### 7.1 Decode terms

```verilog
wire [3:0] ss_idx       = cpu_addr[3:0];

wire addr_ss_aux        = mem_dev_io && (cpu_addr[7:4] == 4'h0);   // $C000–$C00F
wire addr_ss_status     = mem_dev_io && (cpu_addr[7:4] == 4'h1);   // $C010–$C01F
wire addr_ss_monocolor  = mem_dev_io && (cpu_addr[7:0] == 8'h21);  // $C021
wire addr_ss_tbcolor    = mem_dev_io && (cpu_addr[7:0] == 8'h22);  // $C022
wire addr_ss_newvideo   = mem_dev_io && (cpu_addr[7:0] == 8'h29);  // $C029
wire addr_ss_shadow     = mem_dev_io && (cpu_addr[7:0] == 8'h35);  // $C035
wire addr_ss_cyareg     = mem_dev_io && (cpu_addr[7:0] == 8'h36);  // $C036
wire addr_ss_romwrt     = mem_dev_io && (cpu_addr[7:0] == 8'h4E);  // $C04E
wire addr_ss_bootrom    = mem_dev_io && (cpu_addr[7:0] == 8'h4F);  // $C04F
wire addr_ss_vid        = mem_dev_io && (cpu_addr[7:4] == 4'h5);   // $C050–$C05F
wire addr_ss_state      = mem_dev_io && (cpu_addr[7:0] == 8'h68);  // $C068
wire addr_ss_bank       = mem_dev_io && (cpu_addr[7:0] == 8'h73);  // $C073
wire addr_ss_lc         = mem_dev_io && (cpu_addr[7:4] == 4'h8);   // $C080–$C08F
```

### 7.2 Bus select

```verilog
assign softsw_bus_cs = addr_ss_aux    || addr_ss_status
                    || addr_ss_monocolor || addr_ss_tbcolor
                    || addr_ss_newvideo
                    || addr_ss_shadow || addr_ss_cyareg
                    || addr_ss_romwrt || addr_ss_bootrom
                    || addr_ss_vid    || addr_ss_state
                    || addr_ss_bank   || addr_ss_lc;
```

---

## 8. Language Card State Machine (`$C080`–`$C08F`)

The Language Card controls are the only part of `softswitch` that has
sequencing logic (the "two-access arming" rule). All other switches are
purely combinational on a single access.

### 8.1 Address-bit encoding

```
cpu_addr[3]   — Bank select: 0 = Bank 2, 1 = Bank 1
cpu_addr[2]   — Mirror bit (don't care; $C084–$C087 mirror $C080–$C083)
cpu_addr[1:0] — Mode group (0–3)
cpu_rw        — Read (1) or write (0)
```

The three-bit field `{cpu_addr[1], cpu_addr[0], cpu_rw}` produces 8
combinations, decoded as four "groups" × read/write:

### 8.2 State update rules

| Group | addr[1:0] | Addresses | On read | On write |
|:-----:|:---------:|-----------|---------|----------|
| 0     | `00`      | `$C080`,`$C084`,`$C088`,`$C08C` | LCRAM=1, write-protect, reset prewrite | LCRAM=1, write-protect, reset prewrite |
| 1     | `01`      | `$C081`,`$C085`,`$C089`,`$C08D` | LCRAM=0, prewrite step, may arm write | LCRAM=0, write-protect, reset prewrite |
| 2     | `10`      | `$C082`,`$C086`,`$C08A`,`$C08E` | LCRAM=0, write-protect, reset prewrite | LCRAM=0, write-protect, reset prewrite |
| 3     | `11`      | `$C083`,`$C087`,`$C08B`,`$C08F` | LCRAM=1, prewrite step, may arm write | LCRAM=1, write-protect, reset prewrite |

> **Correctness note:** The *read source* (`ss_lcram`) is a function of
> `addr[1:0]` **only** — it must never depend on read vs. write. Group 0
> (`$C080`) selects RAM read and is write-protected; group 1 (`$C081`)
> selects ROM read and arms write-enable. An earlier revision incorrectly
> flipped `ss_lcram` on write accesses to groups 0/1.

### 8.3 Two-access write-enable arming

The "prewrite step" works as follows:

1. On the **first** read access to a group 1 or 3 address (the odd,
   write-enable addresses `$C081`/`$C083` and mirrors):
   - `ss_lc_prewrite ← 1` (arm)
   - `ss_lcwrt` unchanged
2. On the **second consecutive** read to the same class of address (prewrite
   already armed):
   - `ss_lcwrt ← 1` (write-enable committed)
   - `ss_lc_prewrite` remains 1
3. Any **write** access to any `$C08x` address:
   - `ss_lcwrt ← 0` (write-protect)
   - `ss_lc_prewrite ← 0` (reset arm)

**Critical correctness point:** The archive RTL does not track which specific
address was used for the first access; it only tracks whether a "prewrite" read
has occurred. This matches the Apple IIe hardware, where any read to any
arming address counts as the first step, and the second read to any arming
address completes the arm. Only a write-type access (or a group 2 read) resets
the arm.

### 8.4 Bank select

`ss_lcbnk2 ← ~cpu_addr[3]` on every access to `$C080`–`$C08F`. Bank 2 is
selected when addr[3]=0 (`$C080`–`$C087`); Bank 1 when addr[3]=1
(`$C088`–`$C08F`).

### 8.5 Interaction with ALTZP

The `softswitch` module sets `SW_LCBNK2`, `SW_LCRAM`, `SW_LCWRT` independently
of `SW_ALTZP`. The memory controller combines them: when `SW_ALTZP=1`, the LC
RAM is sourced from the auxiliary bank; when `SW_ALTZP=0`, from main. The
`softswitch` module is not involved in this combination.

### 8.6 Summary truth table (reference from the memory architecture doc)

| Address         | Bank | Reads from | Writes to                          |
|-----------------|:----:|------------|-------------------------------------|
| `$C080`/`$C084` | 2    | RAM        | (none — write-protect)              |
| `$C081`/`$C085` | 2    | ROM        | RAM after two consecutive reads     |
| `$C082`/`$C086` | 2    | ROM        | (none — write-protect)              |
| `$C083`/`$C087` | 2    | RAM        | RAM after two consecutive reads     |
| `$C088`/`$C08C` | 1    | RAM        | (none — write-protect)              |
| `$C089`/`$C08D` | 1    | ROM        | RAM after two consecutive reads     |
| `$C08A`/`$C08E` | 1    | ROM        | (none — write-protect)              |
| `$C08B`/`$C08F` | 1    | RAM        | RAM after two consecutive reads     |

---

## 9. Read Data Mux (`cpu_dout`)

When `mem_dev_io && cpu_rw`, the module drives `cpu_dout` with the
appropriate status or register value. The combinational mux is:

```verilog
always @(*) begin
    cpu_dout = 8'h00;
    if (mem_dev_io && cpu_rw) begin
        case (cpu_addr[7:0])
            // Status reads — bit 7 boolean
            8'h11: cpu_dout = {ss_lcbnk2,     7'b0};
            8'h12: cpu_dout = {ss_lcram,      7'b0};
            8'h13: cpu_dout = {ss_ramrd,      7'b0};
            8'h14: cpu_dout = {ss_ramwrt,     7'b0};
            8'h15: cpu_dout = {ss_intcxrom,   7'b0};
            8'h16: cpu_dout = {ss_altzp,      7'b0};
            8'h17: cpu_dout = {ss_intc3rom,   7'b0};
            8'h18: cpu_dout = {ss_80store,    7'b0};
            8'h19: cpu_dout = {~v_blanking,   7'b0};   // VBL active-low
            8'h1A: cpu_dout = {ss_text,       7'b0};
            8'h1B: cpu_dout = {ss_mixed,      7'b0};
            8'h1C: cpu_dout = {ss_page2,      7'b0};
            8'h1D: cpu_dout = {ss_hires,      7'b0};
            8'h1E: cpu_dout = {ss_altcharset, 7'b0};
            8'h1F: cpu_dout = {ss_80col,      7'b0};

            // IIGS registers — full byte
            8'h21: cpu_dout = {ss_monocolor,  7'b0};
            8'h22: cpu_dout = ss_tbcolor;
            8'h29: cpu_dout = ss_newvideo;
            8'h35: cpu_dout = {1'b0, ss_shadow};
            8'h36: cpu_dout = {ss_cpu_speed,  7'b0};

            // System control — bit 7 status
            8'h4E: cpu_dout = {ss_romwrt,     7'b0};
            8'h4F: cpu_dout = {ss_bootrom,    7'b0};

            // STATEREG — packed
            8'h68: cpu_dout = {ss_altzp, ss_page2, ss_ramrd, ss_ramwrt,
                               ss_lcbnk2, ss_lcram, 1'b0, ss_intcxrom};

            // Bank select — low nibble
            8'h73: cpu_dout = {4'b0, ss_bank_sel};

            default: cpu_dout = 8'h00;
        endcase
    end
end
```

---

## 10. Reset State (Power-On Defaults)

All registers reset to the documented Apple IIe power-on state. The system
boots looking like a plain Apple II+ until firmware enables extended features.

| Register           | Reset Value | Rationale |
|--------------------|:-----------:|-----------|
| `ss_80store`       | `0`         | 80-column store off |
| `ss_ramrd`         | `0`         | Reads from main RAM |
| `ss_ramwrt`        | `0`         | Writes to main RAM |
| `ss_intcxrom`      | `0`         | Slot ROMs active in Cx space |
| `ss_altzp`         | `0`         | Main zero page and stack |
| `ss_intc3rom`      | `0`         | External slot 3 ROM |
| `ss_80col`         | `0`         | 40-column display |
| `ss_altcharset`    | `0`         | Normal character set (flashing) |
| `ss_text`          | `1`         | **Text mode on boot** |
| `ss_mixed`         | `0`         | No mixed mode |
| `ss_page2`         | `0`         | Page 1 |
| `ss_hires`         | `0`         | Lo-Res (but TEXT overrides) |
| `ss_an0`           | `1`         | Annunciator 0 high (default) |
| `ss_an1`           | `1`         | Annunciator 1 high |
| `ss_an2`           | `1`         | Annunciator 2 high |
| `ss_dhires`        | `0`         | Double Hi-Res off |
| `ss_bank_sel`      | `4'h0`      | Native aux bank |
| `ss_lcram`         | `0`         | ROM readable at $D000–$FFFF |
| `ss_lcbnk2`        | `1`         | Bank 2 selected (IIe convention) |
| `ss_lcwrt`         | `0`         | Write-protect |
| `ss_lc_prewrite`   | `0`         | Not armed |
| `ss_bootrom`       | `1`         | **Boot ROM overlay active** |
| `ss_romwrt`        | `0`         | ROM writes disabled |
| `ss_shadow`        | `7'b0`      | All shadow inhibits off (shadowing enabled) |
| `ss_cpu_speed`     | `0`         | Slow clock (1.023 MHz) |
| `ss_monocolor`     | `0`         | Colour mode |
| `ss_tbcolor`       | `8'hF0`     | White text on black background |
| `ss_newvideo`      | `8'h00`     | Legacy video mode, no SHR |

---

## 11. Timing

### 11.1 Strobe-to-output latency

All `SW_*` outputs are driven from registered flip-flops. The state change
takes effect on the `posedge clk` following the qualifying `cpu_phi` edge.
Because the memory controller samples these signals during its own CPU slot
(also synchronous to `clk`), the switch change is visible to the MMU on the
very next CPU cycle — exactly matching Apple IIe hardware behaviour where the
switch takes effect on the cycle after the access.

### 11.2 Read data setup

`cpu_dout` is combinational (driven by the `always @(*)` mux). It must settle
before the CPU latches data on the trailing edge of `cpu_phi`. With
`cpu_addr` stable for the entire `cpu_phi` period, the path is:
`cpu_addr → decode → mux → cpu_dout` — a three-level LUT chain, well within
timing at 100 MHz.

### 11.3 Language Card timing

The two-access arming depends on `cpu_phi` gating. Each `cpu_phi` pulse
counts as one access. The `ss_lc_prewrite` flip-flop is updated at
`posedge clk` within the `cpu_phi` guard — ensuring that back-to-back
accesses in consecutive bus cycles correctly advance the arm state without
double-counting due to multiple `clk` edges per bus cycle.

---

## 12. Archive Baseline Analysis

The archive file [rtl_archive/softswitch.v](../../rtl_archive/softswitch.v)
implements the following, which forms the baseline for this design:

### 12.1 What the archive implements correctly

1. **`$C000`–`$C00F` auxiliary memory strobes** — even/odd address parity
   toggling, all 8 switches (80STORE through ALTCHARSET).
2. **`$C050`–`$C05F` video mode strobes** — even/odd parity, TEXT through
   DHIRES including AN3 inversion.
3. **`$C010`–`$C01F` status reads** — bit 7 boolean for all 15 status
   addresses, including `$C019` VBL with correct `~v_blanking` polarity.
4. **`$C080`–`$C08F` Language Card** — complete two-access arming, bank
   select via `addr[3]`, group decode via `{addr[1], addr[0], rw}`.
5. **`$C035` SHADOW** — 7-bit write register with full-byte readback.
6. **`$C036` CYAREG** — bit 7 speed select.
7. **`$C04E`/`$C04F` ROMWRT/BOOTROM** — bit 7 write, bit 7 status readback.
8. **`$C068` STATEREG** — packed read-only composite.
9. **`$C073` BANK_SEL** — 4-bit write, readback.
10. **Power-on defaults** — all match the table in §10 (except TBCOLOR,
    MONOCOLOR, NEWVIDEO which are not implemented).

### 12.2 What the archive is missing (gaps to fill)

| Feature | Address | Archive state | Action required |
|---------|---------|--------------|-----------------|
| MONOCOLOR | `$C021` | Not implemented | Add `ss_monocolor` register + readback |
| TBCOLOR | `$C022` | Not implemented | Add `ss_tbcolor[7:0]` register + readback |
| NEWVIDEO | `$C029` | Not implemented | Add `ss_newvideo[7:0]` register + readback; derive `SW_SHR_EN`, `SW_SHR_MONO` |
| VGCINT | `$C023` | Not implemented | See §13 — interrupt enable/status register |
| SCANINT | `$C032` | Not implemented | See §13 — scan-line interrupt clear |
| `$C019` status name | — | Correct polarity | Document-only: confirm naming (RDVBLBAR) |

### 12.3 Archive design decisions to preserve

- **Async reset**: The archive uses `always @(posedge clk or negedge reset_n)`
  — i.e. asynchronous assertion, synchronous de-assertion. This pattern is
  standard for FPGA (supports initial power-on without a clock) and should be
  preserved.
- **`mem_dev_io` qualification**: Correct — prevents phantom writes. Preserve.
- **`cpu_phi` gating**: Correct — single-cycle strobe. Preserve.
- **Output assignments via `assign`**: Clean and synthesizable. Preserve.

---

## 13. Future Extensions (Not in Archive, Deferred)

These registers are documented in the IIGS soft-switch listing but are not
required for the initial Apple IIe + basic IIGS compatibility target. They
should be added when interrupt support or peripheral emulation is needed.

### 13.1 VGCINT (`$C023`) — VGC Interrupt Register

```
Bit 7: VGC interrupt active (read-only, OR of bits 5–4)
Bit 6: reserved
Bit 5: scan-line interrupt pending (read-only; set by video generator)
Bit 4: external interrupt pending (forced 0 on IIGS)
Bit 3: must be 0
Bit 2: enable 1-second interrupt
Bit 1: enable scan-line interrupt
Bit 0: enable external interrupt
```

When implemented, this register should:
- Accept writes to bits [2:0] (interrupt enables).
- Bits [7:5] are read-only status, latched from external interrupt sources.
- The `irq_scanline` signal from the video generator sets bit 5.
- A write of `0` to bit 5 via `$C032` (SCANINT) clears the pending flag.

### 13.2 SCANINT (`$C032`) — Interrupt Clear

```
Bit 7: must be 0
Bit 6: write 0 to clear 1-second interrupt
Bit 5: write 0 to clear scan-line interrupt
Bits 4–0: must be 0
```

Write-only strobe register. Writing with bit 5 = 0 clears the scan-line
interrupt pending flag in VGCINT.

### 13.3 INTEN (`$C041`) — Mega II Interrupt Enable

```
Bit 4: enable quarter-second interrupts
Bit 3: enable VBL interrupts
Bit 2: enable mouse switch interrupts
Bit 1: enable mouse movement interrupts
```

### 13.4 INTFLAG (`$C046`) — Interrupt Flag / Diagnostics

```
Bit 5: AN3 status (read-only — derivable from ss_dhires)
Bit 4: quarter-second interrupt flag
Bit 3: VBL interrupt flag
Bit 2: mouse switch interrupt flag
Bit 1: mouse movement interrupt flag
```

### 13.5 CLRVBLINT (`$C047`) and CLRXYINT (`$C048`)

Strobe clears for VBL and mouse interrupt flags respectively.

### 13.6 SLTROMSEL (`$C02D`) — Per-Slot ROM Select

Per-slot internal/external ROM control. Not needed when `INTCXROM` handles
all slots as a group.

### 13.7 LANGSEL (`$C02B`) and CHARROM (`$C02C`)

Character generator language selection. Not needed when using a single
character ROM image.

### 13.8 ROMBANK (`$C028`)

ROM banking control/status. Exact bit layout is not fully recoverable from
the OCR source. Deferred.

---

## 14. Verification Plan

### 14.1 Strobe switches (`$C000`–`$C00F`)

For each of the 8 switch pairs:
1. Assert `reset_n` → verify power-on default.
2. Access the ON address (odd) → verify `SW_*` goes high.
3. Access the OFF address (even) → verify `SW_*` goes low.
4. Verify that both reads and writes trigger the strobe (data bus irrelevant).
5. Verify that without `mem_dev_io`, no state change occurs.

### 14.2 Status reads (`$C010`–`$C01F`)

For each status address:
1. Set the corresponding switch via its control strobe.
2. Read the status address → verify bit 7 = 1.
3. Clear the switch → verify bit 7 = 0.
4. Verify bits 6–0 = 0.
5. Special: `$C019` — toggle `v_blanking` input → verify correct polarity.

### 14.3 Video strobes (`$C050`–`$C05F`)

For each of the 8 switch pairs:
1. Verify power-on default (TEXT=1, all others=0, annunciators=1).
2. Access ON/OFF addresses → verify state change.
3. Special: `$C05E`/`$C05F` — verify AN3/DHIRES inversion.

### 14.4 Language Card (`$C080`–`$C08F`)

1. **Bank select**: access `$C080` → `ss_lcbnk2=1`; access `$C088` →
   `ss_lcbnk2=0`.
2. **Single-access write-enable** (Group 0 read): read `$C080` once →
   `ss_lcram=1`, `ss_lcwrt=0`, `ss_lc_prewrite=1`; read again →
   `ss_lcwrt=1`.
3. **Two-access arming** (Group 1 read): read `$C081` once → `ss_lcram=0`,
   `ss_lc_prewrite=1`; read again → `ss_lcwrt=1`.
4. **Write resets arm**: read `$C081` once; then write `$C081` → verify
   `ss_lc_prewrite=0`, `ss_lcwrt=0`.
5. **Group 2 resets everything**: read `$C082` → `ss_lcram=0`, `ss_lcwrt=0`,
   `ss_lc_prewrite=0`.
6. **Mirror**: verify `$C084`–`$C087` behave identically to `$C080`–`$C083`.
7. **Cross-group arm**: read `$C081` (arm); read `$C083` (same arm class) →
   `ss_lcwrt` should be 1 (arm carries across groups 0/1/3).

### 14.5 IIGS registers

1. **NEWVIDEO**: write `$80` to `$C029` → `SW_SHR_EN=1`; read back `$80`.
   Write `$20` → `SW_SHR_MONO=1`; read back `$20`. Verify RMW preserves
   reserved bits.
2. **SHADOW**: write `$1F` to `$C035` → verify `SW_SHADOW[4:0] = 5'b11111`.
   Read back `$1F`.
3. **TBCOLOR**: write `$F0` → white-on-black; write `$9C` → orange-on-green.
   Read back matches.
4. **MONOCOLOR**: write `$80` → mono; write `$00` → colour. Read back.

### 14.6 STATEREG (`$C068`)

Set various combinations of ALTZP, PAGE2, RAMRD, RAMWRT, LCBNK2, LCRAM,
INTCXROM → read `$C068` → verify packed byte matches individual switch
states.

### 14.7 BANK_SEL (`$C073`)

Write `$0F` → `SW_BANK_SEL = 4'hF`. Write `$00` → `SW_BANK_SEL = 4'h0`.
Read back matches low nibble; high nibble = 0.

### 14.8 Bus select (`softsw_bus_cs`)

Verify `softsw_bus_cs` asserts for every decoded address and de-asserts for
non-decoded addresses (`$C030`, `$C090`, etc.).

### 14.9 Integration

Full-system test with the memory controller:
1. Set `80STORE=1`, `PAGE2=1` → write to `$0400` → verify data lands in
   aux bank (memory controller must route via `SW_80STORE` + `SW_PAGE2`).
2. Toggle `RAMRD`/`RAMWRT` → verify data read/write bank changes.
3. Enable LC: two reads to `$C083` → write to `$D000` → verify data stored
   in LC Bank 2 RAM.
4. Enable SHR: write `$80` to `$C029` → verify memory controller switches
   to SHR video DMA sequencer.

---

## 15. Register Summary — Quick Reference

### 15.1 Strobe registers (access-toggled, data ignored)

| Address pair | OFF | ON | Reset | SW_* output |
|-------------|:---:|:--:|:-----:|-------------|
| 80STORE     | `$C000` | `$C001` | 0 | `SW_80STORE` |
| RAMRD       | `$C002` | `$C003` | 0 | `SW_RAMRD` |
| RAMWRT      | `$C004` | `$C005` | 0 | `SW_RAMWRT` |
| INTCXROM    | `$C006` | `$C007` | 0 | `SW_INTCXROM` |
| ALTZP       | `$C008` | `$C009` | 0 | `SW_ALTZP` |
| INTC3ROM    | `$C00A` | `$C00B` | 0 | `SW_INTC3ROM` |
| 80COL       | `$C00C` | `$C00D` | 0 | `SW_80COL` |
| ALTCHARSET  | `$C00E` | `$C00F` | 0 | `SW_ALTCHARSET` |
| TEXT        | `$C050` | `$C051` | 1 | `SW_TEXT` |
| MIXED       | `$C052` | `$C053` | 0 | `SW_MIXED` |
| PAGE2       | `$C054` | `$C055` | 0 | `SW_PAGE2` |
| HIRES       | `$C056` | `$C057` | 0 | `SW_HIRES` |
| AN0         | `$C058` | `$C059` | 1 | `SW_AN0` |
| AN1         | `$C05A` | `$C05B` | 1 | `SW_AN1` |
| AN2         | `$C05C` | `$C05D` | 1 | `SW_AN2` |
| DHIRES (AN3)| `$C05E` | `$C05F` | 0 | `SW_DHIRES` |

### 15.2 Write registers (data-driven)

| Address | Name | Width | Reset | SW_* output |
|---------|------|:-----:|:-----:|-------------|
| `$C021` | MONOCOLOR | 1 (bit 7) | 0 | `SW_MONOCOLOR` |
| `$C022` | TBCOLOR | 8 | `$F0` | `SW_TBCOLOR[7:0]` |
| `$C029` | NEWVIDEO | 8 | `$00` | `SW_SHR_EN`, `SW_SHR_MONO` |
| `$C035` | SHADOW | 7 | `$00` | `SW_SHADOW[6:0]` |
| `$C036` | CYAREG | 1 (bit 7) | 0 | `SW_CPU_SPEED` |
| `$C04E` | ROMWRT | 1 (bit 7) | 0 | `SW_ROMWRT` |
| `$C04F` | BOOTROM | 1 (bit 7) | 1 | `SW_BOOTROM` |
| `$C073` | BANK_SEL | 4 | `$0` | `SW_BANK_SEL[3:0]` |

### 15.3 Language Card (`$C080`–`$C08F`)

| Output | Width | Reset | Meaning |
|--------|:-----:|:-----:|---------|
| `SW_LCRAM` | 1 | 0 | RAM readable at $D000–$FFFF |
| `SW_LCBNK2` | 1 | 1 | Bank 2 selected for $D000–$DFFF |
| `SW_LCWRT` | 1 | 0 | RAM writable at $D000–$FFFF |
| `SW_LC_PREWRITE` | 1 | 0 | Two-access arm state (diagnostic) |

### 15.4 Status reads (`$C011`–`$C01F`, `$C068`)

All read-only. See §4.2 and §4.6 for bit layouts.

---

## 16. Open Items / Future Work

1. **VGCINT / SCANINT** (§13.1–13.2): Required when scan-line interrupts are
   enabled for SHR raster effects. Add when the interrupt framework is ready.
2. **INTEN / INTFLAG / CLRVBLINT / CLRXYINT** (§13.3–13.5): Required for
   VBL interrupt handling. Add alongside VGCINT.
3. **SLTROMSEL** (`$C02D`): Per-slot ROM override. Add when individual slot
   ROM cards are implemented.
4. **SHADOW bit 6** (I/O space remap): Deferred — see memory design doc §7.9.
5. **NEWVIDEO bits 4–1**: Reserved in current Apple IIGS documentation;
   preserve on write. If future extensions define them, update the register
   width and add outputs.
6. **BANK_SEL width**: The archive implements 4 bits (16 banks). The memory
   design doc §7.7 describes an 8-bit `SW_BANK_SEL` for full 16 MB
   addressing. The port width should be expanded to 8 bits when the full
   65816 address space is targeted, with the write register at `$C073`
   accepting all 8 bits of `cpu_din`.
7. **KBD / KBDSTRB interaction**: Resolved. Reads to `$C000` are handled
   entirely by the keyboard controller module; `softswitch` only acts on
   **writes** to `$C000` (CLR80COL strobe). No bus-mux conflict exists.
8. **Paddle trigger** (`$C070`): Implemented by a separate paddle / game
   controller module. Not decoded by `softswitch`.
9. ~~**Border colour**~~: Ignored. Real IIGS uses `$C034` low nibble for
   border; this design does not implement border-colour control.
