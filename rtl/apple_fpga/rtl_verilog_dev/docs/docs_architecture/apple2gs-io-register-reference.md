# Apple IIgs ROM 03 I/O Register Reference

**Project:** Apple FPGA  
**Architecture target:** Apple IIgs ROM 03 / 1 MB motherboard  
**Canonical range:** `$C000-$C0FF` plus the companion `$CFFF` expansion-ROM release strobe  
**Document role:** Authoritative CPU-visible motherboard I/O map  
**Status:** Phase 1 foundation reference  
**Implementation branch:** `architecture-review`

---

## 1. Purpose and authority

This document is the canonical Apple FPGA reference for the Apple IIgs ROM 03 motherboard I/O page.

It defines the software-visible behavior of `$C000-$C0FF`, including:

- Apple II / IIe compatibility soft switches;
- IIgs-native registers;
- read versus write behavior;
- access side effects;
- bit definitions;
- subsystem ownership;
- fast-side versus 1.024-MHz-synchronized access timing;
- reserved addresses;
- slot-device I/O windows;
- known ROM 03 differences from earlier or cross-family Apple II documentation.

**This document supersedes `soft-switches-reformatted.md` as the source of truth.**

`soft-switches-reformatted.md` remains useful only as an OCR-derived historical/indexing artifact. If it disagrees with this document, this document wins.

The detailed behavior of a subsystem may be expanded in a dedicated architecture reference, but such documents must remain consistent with the register ownership and address semantics defined here.

---

## 2. Source-resolution policy

The register map was rebuilt from Apple documentation rather than copied from the existing OCR list.

Source priority for this document is:

1. **Apple IIgs Hardware Reference, Second Edition** — preferred for the ROM 03 / 1 MB-generation hardware where it differs from the original Cortland/beta material.
2. **Apple IIgs Technical Notes**, especially corrections and hardware notes published after the original manuals.
3. **Apple IIgs Firmware Reference, Appendix E** — useful for register names and firmware-visible layouts, but it is a beta-era source and is not allowed to override later hardware corrections.
4. **Apple IIe hardware/reference material** for inherited Mega II compatibility behavior.
5. Schematics and verified real-hardware behavior where Apple documentation is internally inconsistent.
6. Secondary references only as corroboration.

Important examples of this rule:

- `SHADOW` `$C035` bit 5 is the **Text Page 2 shadow inhibit** on the 1 MB board even though the early Firmware appendix says to write zero.
- `CYAREG` `$C036` bit 6 is the **power-on status bit** on the 1 MB board.
- `VGCINT` `$C023` bits 4, 3, and 0 are reserved in the later Hardware Reference; the beta Firmware appendix's external-interrupt fields are not the ROM 03 programming model.
- `STATEREG` uses the corrected bit-7/bit-2 meanings from Technical Note #30.
- `$C073` is **not** a built-in IIgs motherboard bank-select register; `$C073` is associated with RamWorks-style Apple IIe auxiliary-memory hardware and must not be claimed by the ROM 03 motherboard.

---

## 3. Address qualification and notation

### 3.1 `$C0xx` shorthand

This document writes addresses as `$C0xx` for readability.

On the IIgs the I/O/Language-Card region can be reached through banks `$00`, `$01`, `$E0`, and `$E1` according to the machine's memory-state rules.

The important ROM 03 rule is:

- I/O in banks `$E0/$E1` is always available;
- I/O in banks `$00/$01` is enabled when `SHADOW` `$C035` bit 6 (`IOLC`) is clear;
- when that bit is set, the corresponding bank `$00/$01` space becomes contiguous RAM rather than I/O/Language-Card space.

The exact 24-bit memory-map interaction belongs in `apple2gs-memory-reference.md`.

### 3.2 Access notation

| Mark | Meaning |
|---|---|
| `R` | Read has defined behavior. |
| `W` | Write has defined behavior. |
| `R/W` | Both reads and writes have defined behavior. |
| `A` | Merely accessing the address causes a side effect; data value is irrelevant. |
| `R7` | Read bit 7 for the defined boolean state. |
| `R5` | Read bit 5 for the defined boolean state. |
| `RES` | Reserved / no ROM 03 motherboard function; software must not depend on it. |
| `DIAG` | Diagnostic/manufacturing function; not a normal application interface. |

### 3.3 Timing notation

| Mark | Meaning |
|---|---|
| `S` | Authentic slow-side access; synchronize to the 1.024-MHz Apple II / Mega II timing domain. |
| `F` | Fast-side access; no normal 1.024-MHz I/O synchronization. |
| `F/S` | Read is fast-side; write is synchronized to the slow side. |
| `SLOT` | Expansion-slot timing applies; see the future Slotmaker/slot reference. |
| `IR` | Fast interrupt-ROM read path; see §11. |

Unless explicitly listed as a fast-side exception, motherboard I/O accesses are slow-side accesses.

The confirmed fast-side exceptions are:

- `$C035` `SHADOW` — read/write fast;
- `$C036` `CYAREG` — read/write fast;
- `$C037` `DMAREG` — read/write fast;
- `$C02D` `SLTROMSEL` — read fast, write slow;
- `$C068` `STATEREG` — read fast, write slow;
- `$C071-$C07F` interrupt-ROM reads — fast when the interrupt-ROM mapping is active;
- slot-ROM reads routed to **internal** ROM rather than an external card — fast rather than slot-timed.

---

## 4. Canonical master map

### 4.1 `$C000-$C01F` — keyboard and Apple IIe compatibility state

| Address | Canonical name / action | Access | Timing | Owner | Summary |
|---|---|---:|:---:|---|---|
| `$C000` | `KBD` / `CLR80STORE` | R / W | S | Keyboard / Mega II | Read keyboard latch; write disables 80STORE. |
| `$C001` | `KBD` / `SET80STORE` | R / W | S | Keyboard / Mega II | Read keyboard latch; write enables 80STORE. |
| `$C002` | `KBD` / `RDMAINRAM` | R / W | S | Keyboard / Mega II | Read keyboard latch; write selects main RAM for reads. |
| `$C003` | `KBD` / `RDCARDRAM` | R / W | S | Keyboard / Mega II | Read keyboard latch; write selects auxiliary RAM for reads. |
| `$C004` | `KBD` / `WRMAINRAM` | R / W | S | Keyboard / Mega II | Read keyboard latch; write selects main RAM for writes. |
| `$C005` | `KBD` / `WRCARDRAM` | R / W | S | Keyboard / Mega II | Read keyboard latch; write selects auxiliary RAM for writes. |
| `$C006` | `KBD` / `SETSLOTCXROM` | R / W | S | Keyboard / Mega II | Read keyboard latch; write selects external slot ROMs in Cx space. |
| `$C007` | `KBD` / `SETINTCXROM` | R / W | S | Keyboard / Mega II | Read keyboard latch; write selects internal Cx ROM. |
| `$C008` | `KBD` / `SETSTDZP` | R / W | S | Keyboard / Mega II | Read keyboard latch; write selects main ZP/stack/LC image. |
| `$C009` | `KBD` / `SETALTZP` | R / W | S | Keyboard / Mega II | Read keyboard latch; write selects auxiliary ZP/stack/LC image. |
| `$C00A` | `KBD` / `SETINTC3ROM` | R / W | S | Keyboard / Mega II | Read keyboard latch; write selects internal slot-3 ROM. |
| `$C00B` | `KBD` / `SETSLOTC3ROM` | R / W | S | Keyboard / Mega II | Read keyboard latch; write selects external slot-3 ROM. |
| `$C00C` | `KBD` / `CLR80VID` | R / W | S | Keyboard / Mega II | Read keyboard latch; write disables 80-column hardware. |
| `$C00D` | `KBD` / `SET80VID` | R / W | S | Keyboard / Mega II | Read keyboard latch; write enables 80-column hardware. |
| `$C00E` | `KBD` / `CLRALTCHAR` | R / W | S | Keyboard / Mega II | Read keyboard latch; write selects normal character set behavior. |
| `$C00F` | `KBD` / `SETALTCHAR` | R / W | S | Keyboard / Mega II | Read keyboard latch; write selects alternate character set behavior. |
| `$C010` | `KBDSTRB` / `AKD` | R/W A | S | Keyboard | Any access clears keyboard strobe; read bit 7 = any ordinary key currently down. |
| `$C011` | `RDLCBNK2` | R7 | S | Mega II | Bit 7 = LC Bank 2 selected. |
| `$C012` | `RDLCRAM` | R7 | S | Mega II | Bit 7 = LC RAM is selected for reads. |
| `$C013` | `RDRAMRD` | R7 | S | Mega II | Bit 7 = auxiliary RAM selected for reads. |
| `$C014` | `RDRAMWRT` | R7 | S | Mega II | Bit 7 = auxiliary RAM selected for writes. |
| `$C015` | `RDCXROM` | R7 | S | Mega II | Bit 7 = **external slot Cx ROM selected**; 0 = internal Cx ROM. |
| `$C016` | `RDALTZP` | R7 | S | Mega II | Bit 7 = auxiliary ZP/stack/LC image selected. |
| `$C017` | `RDC3ROM` | R7 | S | Mega II | Bit 7 = **external slot-3 ROM selected**; 0 = internal slot-3 ROM. |
| `$C018` | `RD80STORE` | R7 | S | Mega II | Bit 7 = 80STORE enabled. |
| `$C019` | `RDVBLBAR` | R7 | S | Mega II | Bit 7 = 1 when **not** in vertical blank. |
| `$C01A` | `RDTEXT` | R7 | S | Mega II | Bit 7 = text mode enabled. |
| `$C01B` | `RDMIXED` | R7 | S | Mega II | Bit 7 = mixed mode enabled. |
| `$C01C` | `RDPAGE2` | R7 | S | Mega II | Bit 7 = PAGE2 selected. |
| `$C01D` | `RDHIRES` | R7 | S | Mega II | Bit 7 = HIRES selected. |
| `$C01E` | `RDALTCHAR` | R7 | S | Mega II | Bit 7 = alternate character set enabled. |
| `$C01F` | `RD80VID` | R7 | S | Mega II | Bit 7 = 80-column hardware enabled. |

### 4.2 `$C020-$C02F` — IIgs video, ADB/keyboard, slot selection, video counters

| Address | Canonical name | Access | Timing | Owner | Summary |
|---|---|---:|:---:|---|---|
| `$C020` | Reserved | RES | S | — | No cassette output on the IIgs motherboard. |
| `$C021` | `MONOCOLOR` | R/W | S | VGC/video | Bit 7 controls monochrome/color behavior; bits 6-0 reserved/zero. |
| `$C022` | `TBCOLOR` | R/W | S | VGC/video | Bits 7-4 text color; bits 3-0 background color. |
| `$C023` | `VGCINT` | R/W | S | VGC | VGC interrupt status/enables; see §6.3. |
| `$C024` | `MOUSEDATA` | R | S | ADB/keyboard GLU | Mouse X/Y delta and button state. |
| `$C025` | `KEYMODREG` | R | S | ADB/keyboard GLU | Keyboard modifier state. |
| `$C026` | `DATAREG` | R/W | S | ADB/keyboard GLU | ADB/keyboard command/data register. |
| `$C027` | `KMSTATUS` | R/W | S | ADB/keyboard GLU | ADB/keyboard/mouse status and interrupt enables. |
| `$C028` | `ROMBANK` | — | S | — | ROM-bank toggle from other Apple products; **unused on Apple IIgs**. |
| `$C029` | `NEWVIDEO` | R/W | S | VGC/video | IIgs video selection/control. |
| `$C02A` | Reserved | RES | S | — | Reserved. |
| `$C02B` | `LANGSEL` | R/W | S | Character/video | Language/keyboard/video-standard selection. |
| `$C02C` | `CHARROM` | DIAG/R | S | Character generator | Character-ROM diagnostic test access. |
| `$C02D` | `SLTROMSEL` | R/W | **F/S** | CYA + Mega II/Slotmaker | Internal vs external slot ROM selection. |
| `$C02E` | `VERTCNT` | R | S | Mega II video | Vertical video counter bits `V5..VB`. |
| `$C02F` | `HORIZCNT` | R | S | Mega II video | `VA` plus horizontal counter bits `HPE,H5..H0`. |

### 4.3 `$C030-$C03F` — speaker, disk, clock, CYA, SCC, sound

| Address | Canonical name | Access | Timing | Owner | Summary |
|---|---|---:|:---:|---|---|
| `$C030` | `SPKR` | A | S | Mega II / speaker | Access toggles speaker state. |
| `$C031` | `DISKREG` | R/W | S | Disk/IWM glue | 3.5-inch head/select enable control. |
| `$C032` | `SCANINT` | W | S | VGC | Clear one-second / scan-line interrupt status. |
| `$C033` | `CLOCKDATA` | R/W | S | Clock/BRAM GLU | Data to/from RTC/battery-RAM serial interface. |
| `$C034` | `CLOCKCTL` | R/W | S | Clock/BRAM + VGC border | Clock transaction control; bits 3-0 border color. |
| `$C035` | `SHADOW` | R/W | **F** | CYA | I/O/LC and video shadow inhibits. |
| `$C036` | `CYAREG` / Speed | R/W | **F** | CYA | CPU speed, cold-power flag, shadow-all-banks, Disk II speed detectors. |
| `$C037` | `DMAREG` | R/W | **F** | CYA | DMA bank byte. |
| `$C038` | `SCCBREG` | R/W | S | SCC | SCC channel B control. |
| `$C039` | `SCCAREG` | R/W | S | SCC | SCC channel A control. |
| `$C03A` | `SCCBDATA` | R/W | S | SCC | SCC channel B data. |
| `$C03B` | `SCCADATA` | R/W | S | SCC | SCC channel A data. |
| `$C03C` | `SOUNDCTL` | R/W | S | Sound GLU | Sound access control, auto-increment, volume, busy. |
| `$C03D` | `SOUNDDATA` | R/W | S | Sound GLU/DOC | Sound RAM or DOC data. |
| `$C03E` | `SOUNDADRL` | R/W | S | Sound GLU | Low sound address pointer. |
| `$C03F` | `SOUNDADRH` | R/W | S | Sound GLU | High sound address pointer. |

### 4.4 `$C040-$C04F` — Mega II interrupts and reserved system space

| Address | Canonical name | Access | Timing | Owner | Summary |
|---|---|---:|:---:|---|---|
| `$C040` | Reserved | RES | S | — | Apple IIgs does not provide the earlier Apple II game-strobe output here. |
| `$C041` | `INTEN` | R/W | S | Mega II | Mega II interrupt enable/mouse-operation register. |
| `$C042` | Reserved | RES | S | — | Reserved for future system expansion. |
| `$C043` | Reserved | RES | S | — | Reserved for future system expansion. |
| `$C044` | `MMDELTAX` | R | S | Mega II mouse | Signed 8-bit X movement delta. |
| `$C045` | `MMDELTAY` | R | S | Mega II mouse | Signed 8-bit Y movement delta. |
| `$C046` | `INTFLAG` / `DIAGTYPE` | R / DIAG | S | Mega II/system | Interrupt flags and AN3 state; diagnostic hardware also gives this location a diagnostic context. |
| `$C047` | `CLRVBLINT` | W | S | Mega II | Clears VBL and quarter-second interrupt flags. |
| `$C048` | `CLRXYINT` | W | S | Mega II mouse | Clears Mega II mouse interrupt flags. |
| `$C049` | Reserved | RES | S | — | Reserved for future system expansion. |
| `$C04A` | Reserved | RES | S | — | Reserved for future system expansion. |
| `$C04B` | Reserved | RES | S | — | Reserved for future system expansion. |
| `$C04C` | Reserved | RES | S | — | Reserved for future system expansion. |
| `$C04D` | Reserved | RES | S | — | Reserved for future system expansion. |
| `$C04E` | Reserved | RES | S | — | Reserved. **Not ROMWRT on a stock ROM 03 motherboard.** |
| `$C04F` | Reserved | RES | S | — | Reserved. **Not BOOTROM on a stock ROM 03 motherboard.** |

### 4.5 `$C050-$C05F` — legacy display and annunciator strobes

| Address | Canonical action | Access | Timing | Owner | Summary |
|---|---|---:|:---:|---|---|
| `$C050` | `TXTCLR` / graphics | A | S | Mega II video | Select graphics mode. |
| `$C051` | `TXTSET` / text | A | S | Mega II video | Select text mode. |
| `$C052` | `MIXCLR` | A | S | Mega II video | Disable mixed mode. |
| `$C053` | `MIXSET` | A | S | Mega II video | Enable mixed mode. |
| `$C054` | `TXTPAGE1` | A | S | Mega II video/MMU | Select PAGE2=0. |
| `$C055` | `TXTPAGE2` | A | S | Mega II video/MMU | Select PAGE2=1. |
| `$C056` | `LORES` | A | S | Mega II video | Clear HIRES selection. |
| `$C057` | `HIRES` | A | S | Mega II video | Set HIRES selection. |
| `$C058` | AN0 off / clear | A | S | Slotmaker/game I/O | Drive annunciator 0 low/off. |
| `$C059` | AN0 on / set | A | S | Slotmaker/game I/O | Drive annunciator 0 high/on. |
| `$C05A` | AN1 off / clear | A | S | Slotmaker/game I/O | Drive annunciator 1 low/off. |
| `$C05B` | AN1 on / set | A | S | Slotmaker/game I/O | Drive annunciator 1 high/on. |
| `$C05C` | AN2 off / clear | A | S | Slotmaker/game I/O | Drive annunciator 2 low/off. |
| `$C05D` | AN2 on / set | A | S | Slotmaker/game I/O | Drive annunciator 2 high/on. |
| `$C05E` | AN3 off | A | S | Slotmaker/video | Drive AN3 off; IIgs uses this state to select Double/monochrome Hi-Res modes with the other required video switches. |
| `$C05F` | AN3 on | A | S | Slotmaker/video | Drive AN3 on; deselects the AN3-off Double/monochrome Hi-Res selection. |

### 4.6 `$C060-$C070` — buttons, paddles, state/test, paddle trigger

| Address | Canonical name | Access | Timing | Owner | Summary |
|---|---|---:|:---:|---|---|
| `$C060` | `BUTN3` | R7 | S | Game I/O | Pushbutton 3; **not cassette input on IIgs**. |
| `$C061` | `BUTN0` | R7 | S | Game I/O / keyboard | Pushbutton 0 / Command (Open-Apple). |
| `$C062` | `BUTN1` | R7 | S | Game I/O / keyboard | Pushbutton 1 / Option (Closed-Apple). |
| `$C063` | `BUTN2` | R7 | S | Game I/O | Pushbutton 2. |
| `$C064` | `PADDL0` | R7 | S | Game I/O | Paddle timer 0. |
| `$C065` | `PADDL1` | R7 | S | Game I/O | Paddle timer 1. |
| `$C066` | `PADDL2` | R7 | S | Game I/O | Paddle timer 2. |
| `$C067` | `PADDL3` | R7 | S | Game I/O | Paddle timer 3. |
| `$C068` | `STATEREG` | R/W | **F/S** | CYA + Mega II | Packed memory-state register; see §10. |
| `$C069` | Reserved | RES | S | — | Reserved. |
| `$C06A` | Reserved | RES | S | — | Reserved. |
| `$C06B` | Reserved | RES | S | — | Reserved. |
| `$C06C` | Reserved | RES | S | — | Reserved. |
| `$C06D` | `TESTREG` | DIAG | S | Test logic | Diagnostic test-mode register. |
| `$C06E` | `CLRTM` | DIAG/A | S | Test logic | Clear test mode. |
| `$C06F` | `ENTM` | DIAG/A | S | Test logic | Enable test mode. |
| `$C070` | `PTRIG` | A | S | Game I/O | Trigger/restart paddle timing hardware according to the documented game-I/O circuit behavior. |

### 4.7 `$C071-$C07F` — interrupt-ROM read window

| Address | Read behavior | Write behavior | Timing |
|---|---|---|:---:|
| `$C071-$C07F` | Fast-side interrupt ROM bytes when the documented interrupt-ROM mapping is active. | No ROM 03 motherboard register is assigned here by the canonical IIgs register map; do not use for project extensions. | R=`IR`; W=`S` if a slow-side write is presented |

See §11 for the source conflict around cross-family `IOUDIS`/`RDDHIRES` descriptions.

### 4.8 `$C080-$C08F` — Language Card controls

| Address | Bank | Read source | LC writes | Timing |
|---|:---:|---|---|:---:|
| `$C080` | 2 | RAM | disabled | S |
| `$C081` | 2 | ROM | enabled after qualifying two-read prewrite sequence | S |
| `$C082` | 2 | ROM | disabled | S |
| `$C083` | 2 | RAM | enabled after qualifying two-read prewrite sequence | S |
| `$C084` | 2 | RAM | disabled | S |
| `$C085` | 2 | ROM | enabled after qualifying two-read prewrite sequence | S |
| `$C086` | 2 | ROM | disabled | S |
| `$C087` | 2 | RAM | enabled after qualifying two-read prewrite sequence | S |
| `$C088` | 1 | RAM | disabled | S |
| `$C089` | 1 | ROM | enabled after qualifying two-read prewrite sequence | S |
| `$C08A` | 1 | ROM | disabled | S |
| `$C08B` | 1 | RAM | enabled after qualifying two-read prewrite sequence | S |
| `$C08C` | 1 | RAM | disabled | S |
| `$C08D` | 1 | ROM | enabled after qualifying two-read prewrite sequence | S |
| `$C08E` | 1 | ROM | disabled | S |
| `$C08F` | 1 | RAM | enabled after qualifying two-read prewrite sequence | S |

Exact prewrite-latch sequencing is canonicalized in `apple2-memory-reference.md` and must not be re-invented independently here.

### 4.9 `$C090-$C0FF` — seven logical slot device-I/O windows

| Range | Logical slot | Timing | Ownership |
|---|:---:|:---:|---|
| `$C090-$C09F` | 1 | SLOT | Internal slot-1 personality or external slot 1, according to Slotmaker/slot configuration. |
| `$C0A0-$C0AF` | 2 | SLOT | Internal slot-2 personality or external slot 2. |
| `$C0B0-$C0BF` | 3 | SLOT | Slot 3 device I/O; ROM selection has special compatibility rules. |
| `$C0C0-$C0CF` | 4 | SLOT | Internal slot-4 personality or external slot 4. |
| `$C0D0-$C0DF` | 5 | SLOT | Internal slot-5 personality or external slot 5. |
| `$C0E0-$C0EF` | 6 | SLOT | Internal slot-6 personality or external slot 6. |
| `$C0F0-$C0FF` | 7 | SLOT | Internal slot-7 personality or external slot 7. |

The meaning of the sixteen offsets within each window belongs to the selected device, not to the motherboard globally.

The Slotmaker/slot reference will define internal-versus-external selection and the physical select signals.

---

## 5. Keyboard and compatibility-switch details (`$C000-$C01F`)

### 5.1 Keyboard latch reads at `$C000-$C00F`

On the inherited Apple IIe interface, reads from `$C000-$C00F` expose the keyboard latch rather than the write-strobe function associated with the same address.

For the keyboard byte:

- bit 7 = keyboard strobe / unread-key indication;
- bits 6-0 = 7-bit character code.

Writing `$C000-$C00F` performs the corresponding compatibility soft-switch action shown in §4.1; the written data byte is irrelevant.

### 5.2 `$C010` KBDSTRB / any-key-down

Any read or write at `$C010` clears the keyboard strobe.

On a read:

- bit 7 = any ordinary key currently held down;
- bits 6-0 are not the canonical any-key-down status field.

Reading `$C010` therefore has a side effect and should not be used merely as a passive status probe if the keyboard strobe must be preserved.

### 5.3 `$C011-$C01F` status reads

The defined switch state is returned in bit 7.

Two ROM-selection status locations require particular care because their names are easy to interpret backwards:

- `$C015 RDCXROM`: bit 7 = 1 when **external slot Cx ROM** is selected; 0 when internal Cx ROM is selected.
- `$C017 RDC3ROM`: bit 7 = 1 when **external slot-3 ROM** is selected; 0 when internal slot-3 ROM is selected.

Compatibility software should treat the lower bits as non-status data rather than assuming they are a stable constant.

### 5.4 Memory-switch ownership

Detailed effects of `80STORE`, `RAMRD`, `RAMWRT`, `INTCXROM`, `ALTZP`, `INTC3ROM`, and the Language Card belong in `apple2-memory-reference.md` and the future native IIgs memory reference.

This document owns their addresses and status-bit definitions.

---

## 6. IIgs video and ADB registers (`$C021-$C02F`)

### 6.1 `$C021` MONOCOLOR

| Bit | Meaning |
|:---:|---|
| 7 | `0` = color enabled; `1` = monochrome/grayscale treatment for the legacy video path. |
| 6-0 | Reserved; write zero. |

Detailed output behavior belongs in the VGC/video reference.

### 6.2 `$C022` TBCOLOR

| Bits | Meaning |
|---|---|
| 7-4 | Text foreground color number. |
| 3-0 | Text background color number. |

Color number mapping:

| Hex | Color | Hex | Color |
|:---:|---|:---:|---|
| 0 | Black | 8 | Brown |
| 1 | Deep red | 9 | Orange |
| 2 | Dark blue | A | Light gray |
| 3 | Purple | B | Pink |
| 4 | Dark green | C | Green |
| 5 | Dark gray | D | Yellow |
| 6 | Medium blue | E | Aquamarine |
| 7 | Light blue | F | White |

### 6.3 `$C023` VGCINT

ROM 03 programming model from the later Hardware Reference:

| Bit | Access | Meaning |
|:---:|---|---|
| 7 | R | VGC interrupt summary: set when at least one enabled VGC interrupt has active status. |
| 6 | R | One-second interrupt status. |
| 5 | R | Scan-line interrupt status. |
| 4-3 | — | Reserved; do not modify. |
| 2 | R/W | One-second interrupt enable. |
| 1 | R/W | Scan-line interrupt enable. |
| 0 | — | Reserved; do not modify. |

Only enable bits are software-writable. Writes to status/reserved positions do not directly set the hardware status flags.

The early Firmware appendix described an external-interrupt field in bits 4/0; the later Hardware Reference removes it from the IIgs programming model. The ROM 03 implementation follows the later definition above.

Status clearing is performed through `$C032`.

### 6.4 `$C024` MOUSEDATA

The ADB/keyboard controller presents alternating X/Y mouse data through this register.

| Bit | Meaning |
|:---:|---|
| 7 | Button status associated with the currently returned axis: X read reports button 1; Y read reports button 0. |
| 6 | Delta sign: `0` positive, `1` negative. |
| 5-0 | Relative movement magnitude. |

The exact sequencing and interrupt behavior belongs in `apple2gs-adb-reference.md`.

### 6.5 `$C025` KEYMODREG

| Bit | Meaning |
|:---:|---|
| 7 | Command / Open-Apple active. |
| 6 | Option / Closed-Apple active. |
| 5 | Modifier latch updated without an ordinary keypress. |
| 4 | Keypad key active. |
| 3 | Repeat active. |
| 2 | Caps Lock active. |
| 1 | Control active. |
| 0 | Shift active. |

### 6.6 `$C026` DATAREG

CPU-visible ADB/keyboard data/command byte.

When interpreted as an interrupt-result byte by firmware:

| Bit | Meaning |
|:---:|---|
| 7 | Response/data classification. |
| 6 | ABORT valid when asserted in the documented combination. |
| 5 | System/desktop-manager key sequence indication. |
| 4 | Keyboard-buffer flush sequence indication. |
| 3 | ADB service request (`SRQ`) indication. |
| 2-0 | ADB/FDB received-byte-count/status field. |

This register's command protocol is owned by the future ADB reference.

### 6.7 `$C027` KMSTATUS

| Bit | Meaning |
|:---:|---|
| 7 | Mouse register full. |
| 6 | Mouse interrupt enable. |
| 5 | `DATAREG` contains valid data. |
| 4 | Data-register interrupt enable. |
| 3 | Keyboard-data-full status; documented as unreliable/not for normal use. |
| 2 | Keyboard-data interrupt enable; documented as unreliable/not for normal use. |
| 1 | Mouse axis selector/status: `0` = X-register data available; `1` = Y-register data available. |
| 0 | Command register full / controller busy accepting command. |

### 6.8 `$C028` ROMBANK

This location is present in cross-family Apple register lists but the ROM-bank toggle is **not used by the Apple IIgs motherboard**.

The FPGA must not invent ROM 03 behavior here merely because the OCR list names it.

### 6.9 `$C029` NEWVIDEO

| Bit | Meaning |
|:---:|---|
| 7 | `0` Apple II-compatible video; `1` Super Hi-Res/VGC video path. |
| 6 | Linearize Super Hi-Res addressing/control as documented by the VGC. |
| 5 | Legacy Hi-Res/Double-Hi-Res monochrome control (`0` color, `1` monochrome mode selection). |
| 4-1 | Reserved; preserve/keep zero as documented. |
| 0 | Bank-1/monitor latch function; not an application-controlled general-purpose bit. |

Use read-modify-write when changing defined fields.

The exact VGC interaction belongs in `apple2gs-vgc-reference.md`.

### 6.10 `$C02B` LANGSEL

ROM 03 language/video-standard field:

| Bits | Meaning |
|---|---|
| 7-5 | Language/character-set selection. |
| 4 | Video standard: `0` NTSC / 60-Hz family, `1` PAL / 50-Hz family. |
| 3 | Primary/secondary language/keyboard selection. |
| 2-0 | Reserved; write zero. |

Language codes in bits 7-5:

| Code | Primary language |
|:---:|---|
| 0 | USA / Dvorak selection family |
| 1 | UK / USA |
| 2 | French / USA |
| 3 | Danish / USA |
| 4 | Spanish / USA |
| 5 | Italian / USA |
| 6 | German / USA |
| 7 | Swedish / USA |

Character-generator details belong in the future character-generator reference.

### 6.11 `$C02C` CHARROM

Diagnostic address/control point for reading the character ROM in test mode.

It is not a normal application register. Exact test sequencing belongs in the character-generator/diagnostic documentation.

### 6.12 `$C02D` SLTROMSEL

Read is fast-side; write is copied to the slow-side state and therefore synchronized.

| Bit | Meaning (`1`) | Meaning (`0`) |
|:---:|---|---|
| 7 | Use external slot-7 ROM | Use internal slot-7 personality/ROM |
| 6 | Use external slot-6 ROM | Use internal slot-6 personality/ROM |
| 5 | Use external slot-5 ROM | Use internal slot-5 personality/ROM |
| 4 | Use external slot-4 ROM | Use internal slot-4 personality/ROM |
| 3 | Reserved; slot 3 uses `INTC3ROM` compatibility switching | Reserved |
| 2 | Use external slot-2 ROM | Use internal slot-2 personality/ROM |
| 1 | Use external slot-1 ROM | Use internal slot-1 personality/ROM |
| 0 | Reserved | Reserved |

This register selects ROM ownership; device I/O availability and Slotmaker details are covered in the slot reference.

### 6.13 `$C02E/$C02F` video counters

The Mega II video timing counter is exposed as:

- `$C02E`: `V5,V4,V3,V2,V1,V0,VC,VB`;
- `$C02F`: `VA,HPE,H5,H4,H3,H2,H1,H0`.

The nine-bit vertical counter is split across the two registers; `VA` resides in `$C02F`.

Counter ranges and scan-line conversion are defined by Apple IIgs Technical Note #39 and will be carried into the VGC/video timing reference.

---

## 7. System-control registers (`$C030-$C03F`)

### 7.1 `$C030` SPKR

Access toggles the one-bit speaker state.

The physical Hardware Reference describes the canonical speaker soft switch as a read toggle; compatibility code also commonly treats it as an access strobe. The FPGA requirement is that each intended bus access toggles the state **once** and that an implementation wait state cannot duplicate the toggle.

### 7.2 `$C031` DISKREG

| Bit | Meaning |
|:---:|---|
| 7 | 3.5-inch head select (`0` head 0, `1` head 1). |
| 6 | Drive-interface select (`0` 5.25-inch path, `1` 3.5-inch path). |
| 5-0 | Reserved; write zero. |

Detailed IWM/drive interaction belongs in `apple2gs-iwm-reference.md`.

### 7.3 `$C032` SCANINT

VGC interrupt-clear register.

| Bit | Write behavior |
|:---:|---|
| 7 | Reserved. |
| 6 | Write `0` to clear one-second interrupt status; `1` has no clearing effect. |
| 5 | Write `0` to clear scan-line interrupt status; `1` has no clearing effect. |
| 4-0 | Reserved. |

### 7.4 `$C033/$C034` clock/BRAM interface

`CLOCKDATA` `$C033` carries the current data byte.

`CLOCKCTL` `$C034`:

| Bit | Meaning |
|:---:|---|
| 7 | Write `1` to start clock transaction; reads `0` when transfer is complete. |
| 6 | Direction: `0` write to clock/BRAM, `1` read from clock/BRAM. |
| 5 | Keep clock-chip enable asserted after transfer. |
| 4 | Reserved; write zero. |
| 3-0 | RGB border-color number. |

The detailed serial RTC/BRAM protocol belongs in `apple2gs-rtc-reference.md`.

### 7.5 `$C035` SHADOW — ROM 03 / 1 MB board

`SHADOW` is a fast-side CYA register. It is active-high **inhibit** control.

| Bit | Meaning when set to `1` |
|:---:|---|
| 7 | Reserved; do not modify. |
| 6 | Inhibit I/O and Language-Card operation in banks `$00/$01` (`IOLC`). |
| 5 | Inhibit Text Page 2 shadowing — **1 MB / ROM 03-generation board feature**. |
| 4 | Inhibit auxiliary-bank Hi-Res shadowing. |
| 3 | Inhibit Super Hi-Res 32-KB buffer shadowing. |
| 2 | Inhibit Hi-Res Page 2 shadowing. |
| 1 | Inhibit Hi-Res Page 1 shadowing. |
| 0 | Inhibit Text Page 1 shadowing. |

Documented reset state: register cleared, which enables shadowing of all supported video areas and leaves I/O/LC enabled.

The FPGA does not physically reproduce slow/fast RAM, but these bits must retain their software-visible mapping semantics as defined in the memory architecture.

### 7.6 `$C036` CYAREG / Speed — ROM 03 / 1 MB board

Fast-side register.

| Bit | Meaning |
|:---:|---|
| 7 | CPU operating speed: `0` slow / 1.024-MHz mode; `1` fast / ~2.8-MHz mode. |
| 6 | Cold-power status on the 1 MB board. Set by power-on; a key-combination reboot does not alter it. Read/write. |
| 5 | Reserved; do not modify. |
| 4 | Enable shadowing in all high-speed RAM banks when set. Normal system software keeps this clear. |
| 3 | Disk II motor-on detector for slot 7. |
| 2 | Disk II motor-on detector for slot 6. |
| 1 | Disk II motor-on detector for slot 5. |
| 0 | Disk II motor-on detector for slot 4. |

The register is cleared on reset/power-up except for bit 6 on cold power-up of the ROM 03 / 1 MB board.

The per-access slow-I/O synchronizer is independent of bit 7: software does not need to clear bit 7 around each ordinary `$C0xx` access.

### 7.7 `$C037` DMAREG

Fast-side byte register supplying the high address bank used during slot DMA.

Detailed DMA ownership and edge cases belong in `apple2gs-interrupt-dma-reference.md`.

### 7.8 `$C038-$C03B` SCC

| Address | Function |
|---|---|
| `$C038` | SCC channel B control register access. |
| `$C039` | SCC channel A control register access. |
| `$C03A` | SCC channel B data. |
| `$C03B` | SCC channel A data. |

The SCC's internal register-selection protocol is not duplicated here; it belongs in `apple2gs-scc-serial-reference.md`.

### 7.9 `$C03C` SOUNDCTL

Later/verified field layout:

| Bit | Meaning |
|:---:|---|
| 7 | Sound GLU busy/status. |
| 6 | Auto-increment sound address pointer. |
| 5 | Access select: `0` DOC register space, `1` sound RAM. |
| 4 | Reserved; write zero. |
| 3-0 | Master-volume DAC value. |

This corrects the OCR document, which swapped the auto-increment and RAM/DOC select bits.

### 7.10 `$C03D-$C03F` sound data/address

- `$C03D` `SOUNDDATA`: current DOC-register or sound-RAM data byte according to `SOUNDCTL`.
- `$C03E` `SOUNDADRL`: low address-pointer byte.
- `$C03F` `SOUNDADRH`: high address-pointer byte.

Detailed GLU arbitration and DOC semantics belong in `apple2gs-sound-doc-reference.md`.

---

## 8. Mega II interrupt registers (`$C041-$C048`)

### 8.1 `$C040`

There is no stock IIgs game-I/O strobe at `$C040`.

Older Apple II-family material that describes `STROBE` at this address must not be applied to the ROM 03 motherboard.

### 8.2 `$C041` INTEN

| Bit | Meaning when set |
|:---:|---|
| 7-5 | Reserved; write zero. |
| 4 | Enable quarter-second interrupt. |
| 3 | Enable VBL interrupt. |
| 2 | Enable Mega II mouse-button/switch interrupt. |
| 1 | Enable Mega II mouse-movement interrupt. |
| 0 | Enable Mega II mouse operation. |

The Mega II mouse fields exist for firmware/compatibility operation; native applications should use the supported ADB/mouse interfaces rather than inventing a separate mouse driver around these bits.

### 8.3 `$C044/$C045` MMDELTAX/MMDELTAY

Each is an 8-bit two's-complement Mega II mouse movement delta.

These registers are primarily a firmware compatibility mechanism.

### 8.4 `$C046` INTFLAG / DIAGTYPE

Normal read interpretation:

| Bit | Meaning |
|:---:|---|
| 7 | Mouse button currently down. |
| 6 | Mouse button state from previous read. |
| 5 | AN3 state/status. This is the canonical IIgs status source for AN3/Double-Hi-Res state. |
| 4 | Quarter-second interrupt flag. |
| 3 | VBL interrupt flag. |
| 2 | Mega II mouse switch interrupt flag. |
| 1 | Mega II mouse movement interrupt flag. |
| 0 | System IRQ line asserted. |

`DIAGTYPE` is also associated with the IIgs diagnostic/manufacturing context. This document does not assert a normal software-write contract at `$C046`; the exact diagnostic hardware path should be specified only from the ROM 03 diagnostic documentation/schematic when that behavior is implemented.

### 8.5 `$C047` CLRVBLINT

Writing clears the VBL and quarter-second interrupt flags.

Apple's supported reboot sequence explicitly stores zero here before transferring control to RESET.

### 8.6 `$C048` CLRXYINT

Writing clears the Mega II mouse movement/switch interrupt flags.

---

## 9. Legacy video and annunciators (`$C050-$C05F`)

### 9.1 Access strobes

The display switches are triggered by an access; the data value is irrelevant.

The FPGA must ensure a stretched bus cycle triggers the state change only once.

### 9.2 Annunciator polarity

The physical IIgs Hardware Reference defines the lower address of each pair as **off/clear** and the higher address as **on/set**:

- `$C058/$C059` — AN0 off/on;
- `$C05A/$C05B` — AN1 off/on;
- `$C05C/$C05D` — AN2 off/on;
- `$C05E/$C05F` — AN3 off/on.

Some firmware symbol listings use confusing `SETANx`/`CLRANx` names that appear reversed relative to the physical output level. The hardware action above is canonical.

### 9.3 AN3 and Double Hi-Res on the IIgs

Apple IIgs Technical Note #29 explicitly selects the monochrome Hi-Res/Double-Hi-Res family by accessing `$C05E`, described there as **AN3 OFF**, and deselects it with `$C05F`.

Therefore the project must preserve:

- `$C05E` -> AN3 off / relevant Double-Hi-Res selection asserted;
- `$C05F` -> AN3 on / relevant selection deasserted.

Read back the IIgs AN3 state at `$C046` bit 5 rather than relying on cross-family `$C07F` descriptions.

---

## 10. Game I/O and STATEREG (`$C060-$C070`)

### 10.1 Buttons

The defined button state is in bit 7; a set bit represents an asserted/closed button input.

For ROM 03:

- `$C060` is button 3, not cassette input;
- `$C061` is button 0 and is shared with Command/Open-Apple;
- `$C062` is button 1 and is shared with Option/Closed-Apple;
- `$C063` is button 2.

### 10.2 Paddles `$C064-$C067`

All four paddle channels exist.

Bit 7 is high while the corresponding analog timer remains active after a trigger and goes low when the timer expires.

Project implementation rule:

- MCU supplies the four normalized paddle reference values;
- FPGA generates the elapsed-time RC-equivalent pulse;
- pulse width is independent of CPU speed;
- `$C064-$C067` must not be implemented as CPU-cycle counters.

Exact RC transfer/timer/retrigger behavior belongs in `apple2gs-game-io-reference.md`.

### 10.3 `$C068` STATEREG

Read is fast-side; write is synchronized because state exists on both fast and Mega II sides.

Corrected ROM 03 state layout:

| Bit | Meaning |
|:---:|---|
| 7 | `ALTZP`: `1` auxiliary ZP/stack/LC image; `0` main. |
| 6 | `PAGE2`: current page-select state. |
| 5 | `RAMRD`: `1` auxiliary RAM read selected. |
| 4 | `RAMWRT`: `1` auxiliary RAM write selected. |
| 3 | `RDROM`: `1` ROM selected for upper-memory reads; `0` LC RAM selected. |
| 2 | `LCBNK2`: `1` Language-Card Bank 2 selected; `0` Bank 1. |
| 1 | ROMBANK field; not used as an independent IIgs ROM-bank toggle. Keep compatible documented state. |
| 0 | `INTCXROM`: `1` internal Cx ROM selected. |

Technical Note #30 corrected earlier manual descriptions of bits 7 and 2; the values above are canonical.

Writing `STATEREG` changes the corresponding memory state according to the documented IIgs state-register write semantics. It does **not** bypass the Language Card's protected-write sequencing for arbitrary upper-memory writes.

### 10.4 Test-mode registers `$C06D-$C06F`

These are manufacturing/diagnostic controls:

- `$C06D` `TESTREG`;
- `$C06E` `CLRTM`;
- `$C06F` `ENTM`.

Normal software must not depend on them. Detailed self-test behavior is outside the initial FPGA functional target unless ROM 03 diagnostics require it for compatibility testing.

### 10.5 `$C070` PTRIG

Access triggers the four analog paddle timers.

The project reproduces the hardware-time result in FPGA logic; the MCU must not service a CPU read/trigger request synchronously.

---

## 11. `$C071-$C07F`: interrupt ROM and cross-family conflicts

This range is the most commonly misdocumented part of the inherited soft-switch lists.

### 11.1 Canonical IIgs read behavior

Apple's IIgs Hardware Reference states that reads from `$C071-$C07F` are handled as **high-speed interrupt ROM** accesses and do not slow the CPU when the interrupt-ROM mapping is active.

The short interrupt service code physically belongs to system ROM and is exposed through this range so interrupt processing can work with the IIgs memory/shadow architecture.

`SETINTCXROM`/`SETSLOTCXROM` do not redefine this interrupt-ROM path.

The exact memory-state condition under which the interrupt ROM is visible belongs in `apple2gs-memory-reference.md`.

### 11.2 `$C073` is not a motherboard BANKSEL register

The frequently seen `$C073 BANKSEL` definition comes from RamWorks-style auxiliary-memory expansion hardware for Apple IIe systems.

It is **not** a ROM 03 motherboard register.

Consequences for this project:

- `rtl/softswitch.v` must eventually stop treating `$C073` as a built-in IIgs bank selector;
- any RamWorks-compatible extension must be documented as an optional project/expansion-card feature, not as motherboard architecture;
- `$C073` must not displace the IIgs interrupt-ROM read window.

### 11.3 `$C07E/$C07F` IOUDIS/RDDHIRES ambiguity

Cross-family Apple II tables often assign `IOUDIS` and `RDDHIRES` to `$C07E/$C07F`.

For the IIgs, later evidence is stronger for the following model:

- the Hardware Reference's core I/O-processing description says reads of the entire `$C071-$C07F` range are interrupt-ROM reads;
- IIgs Technical Note #29 selects/deselects AN3/Double-Hi-Res directly with `$C05E/$C05F` and does not require an IIe/IIc-style IOUDIS sequence;
- `$C046` bit 5 provides the IIgs AN3 status readback;
- the Apple Technical Notes index associates `RDIOUDIS` with IIe/IIc material, not IIgs programming guidance.

Therefore **the Apple FPGA ROM 03 architecture will not implement `$C07E/$C07F` as the canonical IIgs DHIRES status interface**.

Reads follow the interrupt-ROM rule above. No stock ROM 03 motherboard register is assigned here for project software use.

If future schematic/real-hardware verification demonstrates a write-only inherited Mega II side effect at `$C07E/$C07F`, that effect may be added without changing the canonical read behavior. Until then, project extensions must not use these addresses.

---

## 12. Language Card controls (`$C080-$C08F`)

### 12.1 Address encoding

- address bit 3: `0` Bank 2, `1` Bank 1;
- bit 2: mirror/don't-care for the basic four-state decode;
- bits 1-0 select RAM/ROM read source and write-enable/prewrite behavior.

### 12.2 Protected write sequence

The Language Card write-enable latch is deliberately protected.

For the write-enabled entries (`$C081/$C083`, mirrors `$C085/$C087`, and Bank-1 equivalents `$C089/$C08B/$C08D/$C08F`), the required qualifying read sequence must be respected exactly as described in `apple2-memory-reference.md`.

A wait state must not accidentally turn one CPU access into two prewrite transitions.

### 12.3 Status linkage

- `$C011` reports selected LC bank in bit 7.
- `$C012` reports ROM-versus-RAM read source in bit 7.
- `$C068` exposes the same architectural state in packed form.

---

## 13. Slot device-I/O space (`$C090-$C0FF`)

### 13.1 Seven logical windows

Each logical Apple II slot owns sixteen device-I/O addresses:

- slot 1: `$C090-$C09F`;
- slot 2: `$C0A0-$C0AF`;
- slot 3: `$C0B0-$C0BF`;
- slot 4: `$C0C0-$C0CF`;
- slot 5: `$C0D0-$C0DF`;
- slot 6: `$C0E0-$C0EF`;
- slot 7: `$C0F0-$C0FF`.

The selected internal device or external card defines the meaning of each offset.

### 13.2 Timing

External slot transactions use authentic Apple II/IIgs slot timing and are synchronized to PH0.

Internal motherboard personalities may implement the same logical slot without physically driving an external card, but software-visible selection and addressing must remain authentic.

### 13.3 Project extensions may not steal authentic slot space silently

Current project RTL decodes `$C0F0-$C0F6` for `spi_flash_master`.

That overlaps the authentic slot-7 device-I/O window.

This may remain only as a deliberately documented extension with a compatibility/enable policy or be moved to a non-conflicting project interface. It must not appear in this architecture reference as stock IIgs hardware.

The same rule applies to existing custom communication channels in slot-address ranges.

---

## 14. Companion `$CFFF` expansion-ROM release strobe

`$CFFF` is outside `$C000-$C0FF`, but it is inseparable from the slot-ROM architecture.

An access to `$CFFF` releases/deselects the currently selected `$C800-$CFFF` expansion-ROM owner (`CLRROM`/`CLRC8ROM`).

The active-slot and C8-ROM ownership state will be specified fully in `apple2gs-expansion-slots-slotmaker-reference.md`.

---

## 15. Reset-state policy

### 15.1 General rule

Reset values must follow documented ROM 03 hardware behavior where Apple specifies them or where ROM firmware depends on them.

If a register/bit has no reliable documented reset value and is not compatibility-critical, the project may reset it to zero. Such a zero is a **project choice**, not a retroactive claim about original hardware.

### 15.2 Known system-register reset behavior

- `SHADOW` `$C035`: cleared on reset; shadowing is therefore enabled for the supported video regions and I/O/LC remains enabled.
- `CYAREG` `$C036`: cleared on reset/power-up except ROM 03 / 1 MB-board bit 6 is set on cold power-on and is not changed by a key-combination reboot.
- VGC/Mega II interrupt enables must come up in the documented reset state; exact per-source reset values will also be checked in the interrupt reference.

### 15.3 Project bootstrap state is not an IIgs register reset

The project-specific bootstrap-ROM overlay and ROM-load write gate are controlled by external reset and internal FPGA boot state.

They do **not** occupy `$C04E/$C04F`, `$C073`, or any other authentic/reserved IIgs I/O address.

---

## 16. Current RTL discrepancies to fix later

This section records differences between the current repository and the architecture. These are implementation-review tasks, not alternate architecture.

### 16.1 `$C000-$C00F` read/write separation

Current `rtl/softswitch.v` applies most `$C000-$C00F` compatibility-switch actions on an address access without restricting them to writes.

That is incorrect for the IIe/IIgs compatibility interface:

- reads of `$C000-$C00F` return the keyboard latch;
- reads must not alter the write-only compatibility switches;
- writes perform the corresponding switch action.

The RTL decoder/state-update logic must separate the keyboard read path from the soft-switch write path.

### 16.2 `$C04E/$C04F`

Current `rtl/softswitch.v` implements:

- `$C04E` as `ROMWRT`;
- `$C04F` as `BOOTROM`.

For ROM 03 these addresses are reserved for future system expansion.

The project bootstrap overlay and ROM-load write gate must move to non-CPU-visible internal control or an explicitly separated project-extension mechanism.

### 16.3 `$C073`

Current `rtl/softswitch.v` implements a project auxiliary-bank selector at `$C073`.

That is not a stock IIgs motherboard register and conflicts with the IIgs interrupt-ROM read window.

It must be removed from the motherboard map or reclassified as an optional RamWorks-style extension with explicit enable/isolation behavior.

### 16.4 Annunciator polarity

Current RTL comments/state naming around `$C058-$C05F` must be checked against the physical off/on behavior:

- even address -> annunciator off;
- odd address -> annunciator on;
- `$C05E` -> AN3 off / IIgs Double-Hi-Res selection state;
- `$C05F` -> AN3 on.

Signal names should not override the physical action.

### 16.5 Paddle addresses and timing

The old OCR document incorrectly treated `$C065-$C067` as reserved.

They are paddle channels 1-3.

Current CPU-cycle-based paddle decrement logic must be replaced by the locked RC-equivalent elapsed-time implementation.

### 16.6 Cassette/game strobe

Any current cassette behavior at `$C020` or `$C060`, and any Apple II game-strobe assumption at `$C040`, must be removed from the authentic ROM 03 path.

### 16.7 `SOUNDCTL`

Verify RTL uses:

- bit 6 auto-increment;
- bit 5 DOC-versus-sound-RAM select;
- bits 3-0 volume;
- bit 7 busy.

### 16.8 `VGCINT`

Do not implement the beta Firmware appendix's obsolete external-interrupt enable/status fields as functional ROM 03 VGC interrupts.

Bits 4-3 and bit 0 are reserved in the later Hardware Reference.

### 16.9 `$C0F0-$C0F6` SPI flash extension

The current project SPI-flash block occupies authentic slot-7 device-I/O addresses.

It must be explicitly isolated/re-mapped or documented as an extension that intentionally replaces slot-7 I/O when enabled.

---

## 17. Verification requirements

The canonical I/O decoder should eventually be verified against at least the following.

### 17.1 Decode and ownership

1. Every `$C000-$C0FF` address resolves to exactly one canonical motherboard owner or a selected slot device.
2. Reserved addresses do not accidentally alter state.
3. Project extensions cannot claim authentic/reserved addresses unless explicitly enabled as a documented compatibility trade-off.
4. I/O decode is available in `$E0/$E1` and follows `SHADOW.IOLC` in `$00/$01`.

### 17.2 Timing

5. Normal motherboard I/O uses authentic slow-side synchronization.
6. `$C035-$C037` are fast-side.
7. `$C02D` and `$C068` reads are fast while writes are slow-side synchronized.
8. interrupt-ROM reads `$C071-$C07F` are fast when mapped.
9. slot I/O uses authentic slot timing.

### 17.3 Side effects

10. Reads of `$C000-$C00F` return keyboard data and do not mutate the corresponding write-only soft switch.
11. Writes of `$C000-$C00F` perform exactly one corresponding soft-switch action.
12. `$C015/$C017` report external-ROM-selected polarity in bit 7.
13. A stretched CPU access causes each action/strobe exactly once.
14. `$C010` clears keyboard strobe exactly once.
15. `$C030` toggles the speaker exactly once per intended access.
16. `$C050-$C05F` change the corresponding video/annunciator state once.
17. `$C070` triggers paddle hardware once per architectural trigger event.
18. Language-Card prewrite state does not double-advance because of a wait state.
19. `$CFFF` releases the current expansion ROM owner.

### 17.4 Register contents

20. ROM 03 `SHADOW` bit 5 is implemented.
21. ROM 03 `CYAREG` bit 6 cold-power behavior is implemented.
22. corrected `STATEREG` bits 7 and 2 are implemented.
23. `VGCINT` reserved bits do not become functional external interrupt fields.
24. all four paddle reads exist.
25. `C046` bit 5 reports AN3 state.
26. normal ROM 03 operation has no CPU-visible `$C04E/$C04F` bootstrap controls and no built-in `$C073` auxiliary-bank selector.

---

## 18. Deferred subsystem detail

The following is deliberately cross-referenced rather than duplicated:

- memory bank switching / Language Card / `STATEREG` write semantics -> `apple2-memory-reference.md` and future `apple2gs-memory-reference.md`;
- VGC interrupt/video register interaction -> `apple2gs-vgc-reference.md`;
- ADB command protocol -> `apple2gs-adb-reference.md`;
- RTC/battery-RAM serial protocol -> `apple2gs-rtc-reference.md`;
- IWM/drive details -> `apple2gs-iwm-reference.md`;
- SCC internal register protocol -> `apple2gs-scc-serial-reference.md`;
- Sound GLU/DOC semantics -> `apple2gs-sound-doc-reference.md`;
- game-I/O RC and button electrical behavior -> `apple2gs-game-io-reference.md`;
- slot selection, internal ports, C8 ownership, Slotmaker, and DMA -> `apple2gs-expansion-slots-slotmaker-reference.md` and `apple2gs-interrupt-dma-reference.md`.

Those documents may add detail but must not move or redefine the addresses established here without an architecture review.

---

## 19. Primary sources and corrections used

### 19.1 Apple IIgs Hardware Reference, Second Edition

Primary source for:

- I/O bank qualification;
- fast/slow I/O structure;
- `SHADOW` including the 1 MB-board bit 5;
- `CYAREG`/Speed including ROM 03 bit 6;
- VGC interrupt definition;
- legacy video soft switches;
- annunciator physical off/on behavior;
- game-I/O/button/paddle architecture;
- slot and peripheral organization.

### 19.2 Apple IIgs Firmware Reference, Appendix E

Used for canonical firmware names and many register field layouts, but treated as beta-era material where later Apple documentation corrected it.

Notable corrections in this document include:

- ROM 03 `SHADOW` bit 5;
- later VGCINT reserved bits;
- annunciator action naming interpreted by physical state rather than misleading labels.

### 19.3 Apple IIgs Technical Note #30 — Hardware Reference Updates

Used for corrected `STATEREG` meanings, especially:

- bit 7 `ALTZP`: `1` auxiliary;
- bit 2 `LCBNK2`: `1` Bank 2.

### 19.4 Apple IIgs Technical Note #29 — Monochrome High-Resolution Mode

Used to resolve AN3/Double-Hi-Res behavior:

- `$C05E` selects AN3 off / mode selection;
- `$C05F` deselects it.

### 19.5 Apple IIgs Technical Note #39 — Mega II Video Counters

Used for `$C02E/$C02F` counter bit layout and scan-line interpretation.

### 19.6 Apple IIgs Technical Note #49 — Rebooting (Really)

Used as corroboration for `STATEREG`, `INTEN`, and `CLRVBLINT` behavior in the supported firmware reset path.

### 19.7 Apple IIgs Technical Note #68 — Tips for I/O Expansion Slot Card Design

Primary timing source for:

- `/M2SEL` slow-side qualification;
- fast-side exceptions `$C035-$C037`;
- fast reads / slow writes of `$C02D` and `$C068`;
- interrupt-ROM fast reads;
- slot/PH0 timing.

### 19.8 Apple IIe reference material

Used only for behavior deliberately inherited through Mega II, such as keyboard latch/strobe and Language Card sequencing.

### 19.9 RamWorks documentation

Used specifically to identify `$C073 BANKSEL` as a third-party Apple IIe auxiliary-memory register rather than a stock IIgs motherboard register.

---

## 20. Architectural rules locked by this document

1. `apple2gs-io-register-reference.md` is the source of truth for the ROM 03 `$C000-$C0FF` motherboard map.
2. `soft-switches-reformatted.md` is no longer authoritative.
3. `$C020`, `$C040`, and `$C049-$C04F` have no stock ROM 03 function.
4. `$C04E/$C04F` must not be used for the project bootstrap controls.
5. `$C073` is not a built-in IIgs motherboard BANKSEL register.
6. `$C064-$C067` are all valid paddle channels.
7. `$C060` is button 3, not cassette input.
8. Annunciator physical action is even=off, odd=on; `$C05E` is AN3 off and `$C05F` is AN3 on.
9. IIgs AN3 status is available at `$C046` bit 5.
10. `$C071-$C07F` reads are the IIgs interrupt-ROM path when mapped; project extensions must not occupy the range.
11. `SHADOW` bit 5 and `CYAREG` bit 6 are required ROM 03 / 1 MB-board behavior.
12. `VGCINT` bit 0 and bits 4-3 are reserved in the canonical ROM 03 definition.
13. `SOUNDCTL` bit 6 is auto-increment and bit 5 selects sound RAM versus DOC.
14. `$C035-$C037` are fast-side; `$C02D/$C068` are read-fast/write-slow.
15. All other normal motherboard/slot I/O retains authentic 1.024-MHz-side synchronization unless a later authoritative source documents another fast-side exception.
