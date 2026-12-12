# Apple II Disk II Interface Card Reference

Source: Reconstructed from *Beneath Apple DOS* (Worth & Lechner, 1981),
*Apple II Reference Manual*, the canonical Wozniak P5/P6 PROM, the IWM
specification, and cross-checked against the C-language reference emulator
in [`rtl_archive/disk_drive/disc_drive.c`](../../rtl_archive/disk_drive/disc_drive.c)
and the personal Apple II reverse-engineering notes for the Disk II PROM
boot sequence.

This document is a **hardware/architectural reference** for the original
Disk II Interface Card (Apple part number 650-X104, controller card P/N
650-X101) as installed in slot 6 of an Apple II / II+ / IIe / IIgs. It
covers the floppy-drive electromechanical model, the Group Code Recording
(GCR) 6-and-2 nibble format, the 16-sector DOS 3.3 / ProDOS track layout,
all soft switches at `$C0E0`–`$C0EF`, the canonical 256-byte boot PROM,
and CPU-visible data rates at the standard 1.0 MHz bus clock.

Companion document: the FPGA-side block sits inside the onboard I/O
controller — see [onboard_io_design_2026-03-23.md](../docs_design/onboard_io_design_2026-03-23.md)
§15 (Disk II controller addendum).

---

## 1. Overview

The Disk II is a 5.25-inch single-sided, soft-sectored floppy drive with a
35-track usable surface (track 0 outermost). The controller card is purely
a state-shift register driving the drive head — *all* bit-level decoding,
sector framing, address-mark recognition, and checksum verification are
performed in 6502 software (RWTS).

Key parameters:

| Parameter                  | Value                                    |
|----------------------------|------------------------------------------|
| Disc geometry              | 35 tracks × 16 sectors × 256 bytes       |
| Total capacity (formatted) | 143,360 bytes (140 KiB)                  |
| Nibbles per track          | ~6,656 (raw); ~6,250 used                |
| Rotational speed           | 300 RPM (200 ms per revolution)          |
| Bit cell                   | 4 μs (250 kbit/s raw)                    |
| Nibble (byte) period       | 32 μs (8 bit cells, MSB-first)           |
| Stepper                    | 4-phase, 2 phases-per-track (half-track) |
| Head load                  | Implicit on motor-on; ~150 ms spin-up    |
| Encoding                   | GCR 6-and-2 (Apple DOS 3.3 / ProDOS)     |
| Boot PROM                  | 256 bytes at `$Cs00` (slot s = 6 → `$C600`) |

The controller card carries **no microprocessor**. Slot DEVSEL strobes
(`$C0s0`–`$C0sF`, where `s = $8 + slot`) drive a 74LS259 addressable latch
and an MC3470 read-amplifier; the 6502 polls the data-latch shift register
through `$C0sC` every 32 µs or faster to read each nibble.

---

## 2. Drive Electromechanical Model

### 2.1 Stepper Motor (Track Positioning)

The head is moved by a 4-phase stepper. Each track is reached by activating
two adjacent phases (a half-track), then the previous phase is released and
the next adjacent phase asserted. The full sequence covers **80 half-tracks**
(0–79); standard DOS uses only even half-tracks (tracks 0–34).

Phase activation is a pair of soft switches per phase:

| Address  | Mnemonic | Action                              |
|----------|----------|-------------------------------------|
| `$C0s0`  | PHASE0OFF| De-energize stepper magnet 0        |
| `$C0s1`  | PHASE0ON | Energize stepper magnet 0           |
| `$C0s2`  | PHASE1OFF| De-energize stepper magnet 1        |
| `$C0s3`  | PHASE1ON | Energize stepper magnet 1           |
| `$C0s4`  | PHASE2OFF| De-energize stepper magnet 2        |
| `$C0s5`  | PHASE2ON | Energize stepper magnet 2           |
| `$C0s6`  | PHASE3OFF| De-energize stepper magnet 3        |
| `$C0s7`  | PHASE3ON | Energize stepper magnet 3           |

Stepping logic (from the emulator C reference and confirmed against the
RWTS seek routine):

1. The current head position is a `curr_phase` value in `[0..79]`.
2. The four magnets form a 4-bit mask `step_phase`. A given `$C0sX` access
   sets or clears one bit of that mask. Both reads **and** writes have the
   same effect (this is a *bit-set/bit-clear* address pair, not a write
   latch); RWTS uses `LDA $C0s1` (read access) to assert phase 0.
3. The head moves only when the magnet *opposite* the cog (i.e. at
   `curr_phase mod 4`) is **off** and exactly one *adjacent* magnet is on:
   - Adjacent at `(curr_phase + 1) mod 4` on  → direction = +1
   - Adjacent at `(curr_phase + 3) mod 4` on  → direction = −1
   - Both adjacent magnets on, or both off  → no motion
4. `curr_phase ← saturate(curr_phase + direction, 0, 79)`.
5. Track number = `curr_phase >> 1` (half-tracks round down).

The typical seek subroutine pulses a phase on, waits ~10 ms, pulses the
next-adjacent phase on, waits, releases the previous, etc. RWTS uses a
slow-start ramp (with delays controlled by zero-page locations `$0478` /
`$04F8`) to avoid stepper resonance.

### 2.2 Motor Enable

| Address  | Mnemonic | Action            |
|----------|----------|-------------------|
| `$C0s8`  | MOTOROFF | Spin drive down   |
| `$C0s9`  | MOTORON  | Spin drive up     |

Either read or write of these addresses sets/clears the motor enable. The
drive takes ~150 ms to reach stable speed after `MOTORON`; RWTS waits
0.95 s (the canonical `$FB1E` MON_WAIT loop with `A=$86`). The Disk II has
**no spin-down delay** in the controller — software typically holds the
motor on for ~1 s after the last access to amortize seek latency.

### 2.3 Drive Select (Two-Drive Daisy-Chain)

| Address  | Mnemonic   | Action                       |
|----------|------------|------------------------------|
| `$C0sA`  | DRV1SELECT | Select drive 1 (D1)          |
| `$C0sB`  | DRV2SELECT | Select drive 2 (D2)          |

Only one drive is electrically active at a time. Selecting a drive also
implicitly loads its head (but motor must be separately enabled).

### 2.4 Data Register / Mode Latches (Q6 / Q7)

The Wozniak controller carries a state machine built from two flip-flops
named **Q6** and **Q7** (after the 74LS323 shift-register outputs in the
schematic). Their state, together with the 8-bit shift register, define
read/write/sense behavior:

| Address  | Mnemonic | Latch state after access | Function                          |
|----------|----------|--------------------------|-----------------------------------|
| `$C0sC`  | Q6L      | Q6 ← 0                   | **Data shift register**: in read mode, returns the current nibble (bit 7 = 1 when a complete byte is in the shifter). In write mode, advances the write shifter.|
| `$C0sD`  | Q6H      | Q6 ← 1                   | **Latch write data**: writing here latches the byte to be written; reading returns a "status" byte (bit 7 = 1 if write-protected; lower bits undefined).|
| `$C0sE`  | Q7L      | Q7 ← 0                   | Set **read mode**. Any access reads back a self-sync-like random byte.|
| `$C0sF`  | Q7H      | Q7 ← 1                   | Set **write mode**. Any access reads back a self-sync-like random byte.|

The conventional mode encoding is `(Q7, Q6)`:

| Q7 | Q6 | Mode                                            |
|----|----|-------------------------------------------------|
| 0  | 0  | Read data shifter (`$C0sC`)                      |
| 0  | 1  | Sense write-protect / read status (`$C0sD`)      |
| 1  | 0  | Write byte from latch to disk (`$C0sC` in WR)    |
| 1  | 1  | Load write-latch from `cpu_din` (`$C0sD` in WR)  |

Practical RWTS sequencing:

- **Read**: `LDA $C0sE` (Q7←0, read mode), then poll `$C0sC` in a tight
  loop. The shifter MSB sets when a complete byte aligned to a 1-bit is
  in place; software watches for `$D5` (the address-field prologue) to
  frame.
- **Write**: `LDA $C0sF` (Q7←1, write mode), then alternate
  `STA $C0sD` (load latch with next byte) and `LDA $C0sC` (start the
  write). Each pair must complete in ≤ 32 µs to maintain the 4 µs bit
  cell with the LS166 shift register clocked by Q3 / Q4 from the slot.

---

## 3. Bit-Level Format (GCR 6-and-2)

### 3.1 Self-Sync Bytes

A *self-sync* byte is `$FF` shifted left by two zero-bits between bytes,
producing a 10-bit pattern (`1111111100`) that any starting alignment
will recover within at most 9 bit cells. Gaps between sectors are paved
with self-sync bytes so RWTS can re-align after any read latency.

### 3.2 Disk-Byte Alphabet (64 codes)

To survive the 1-zero/2-consecutive-zero MFM-like channel constraint, all
on-disk bytes are restricted to a 64-element alphabet with bit-7 always
set and at most one pair of consecutive zero bits in `D6..D0`. The table
(from `disc_drive.c`):

```
0x96 0x97 0x9A 0x9B 0x9D 0x9E 0x9F 0xA6
0xA7 0xAB 0xAC 0xAD 0xAE 0xAF 0xB2 0xB3
0xB4 0xB5 0xB6 0xB7 0xB9 0xBA 0xBB 0xBC
0xBD 0xBE 0xBF 0xCB 0xCD 0xCE 0xCF 0xD3
0xD6 0xD7 0xD9 0xDA 0xDB 0xDC 0xDD 0xDE
0xDF 0xE5 0xE6 0xE7 0xE9 0xEA 0xEB 0xEC
0xED 0xEE 0xEF 0xF2 0xF3 0xF4 0xF5 0xF6
0xF7 0xF9 0xFA 0xFB 0xFC 0xFD 0xFE 0xFF
```

Each on-disk byte encodes 6 user bits. Four special prologue/epilogue
bytes (`$D5 $AA $96`, `$D5 $AA $AD`, `$DE $AA $EB`) sit *outside* this
alphabet and are reserved as address-field / data-field marks.

### 3.3 4-and-4 Encoding (Address Field)

Track / sector / volume / checksum in the address field are written as
two adjacent bytes per logical byte:

```
encoded_hi = ((value >> 1) & $55) | $AA
encoded_lo = ((value     ) & $55) | $AA
decoded    = ((encoded_hi & $55) << 1) | (encoded_lo & $55)
```

This guarantees both bytes are in the 64-byte alphabet.

### 3.4 6-and-2 Encoding (Data Field)

256 user bytes → 342 6-bit "nibbles" → 343 disk bytes (with checksum):

1. Split each user byte into a 6-bit top and 2-bit bottom.
2. Pack the bottom 2-bit halves three-at-a-time into 86 low-bit nibbles
   (the first 86 positions of the 342-nibble buffer).
3. Append the 256 top-6-bit halves.
4. XOR-chain the 342 nibbles to produce one trailing checksum nibble.
5. Map each 6-bit nibble through the `diskbyte[]` table → 343 disk bytes.

The encoder/decoder pair in `disc_drive.c::encode_62 / decode_62` is the
canonical algorithm.

---

## 4. Track Layout (DOS 3.3 / ProDOS 16-Sector)

A track is exactly 6,250 disk bytes (200 ms ÷ 32 µs). The standard layout
written by RWTS FORMAT is:

```
[Gap 1: 48 × self-sync $FF]
  [Address field × 16 sectors:
     Prologue   : $D5 $AA $96
     Volume 4&4 : 2 bytes
     Track  4&4 : 2 bytes
     Sector 4&4 : 2 bytes
     Checksum 4&4 (VOL ^ TRK ^ SEC): 2 bytes
     Epilogue   : $DE $AA $EB
  [Gap 2: 6 × self-sync $FF]
     Data field:
        Prologue : $D5 $AA $AD
        343 nibbles (342 + checksum)
        Epilogue : $DE $AA $EB
  [Gap 3: 27 × self-sync $FF]
  ] × 16
```

Per-sector contribution: 14 (address) + 6 (gap2) + 346 (data) + 27 (gap3)
= **393 bytes/sector** × 16 = 6,288 bytes plus the 48-byte gap1, slightly
over a revolution. The nibbliser in `disc_drive.c::nibblize_track`
produces ~6,656 bytes per track (44+16·(14+6+346+27) including
end-of-track padding); the extra bytes are absorbed by varying gap-3
length on a real drive.

### 4.1 Logical-to-Physical Sector Mapping

`.dsk` and `.po` images store sectors in *logical* order. The Disk II
writes them to disk in a *physical* (interleaved) order to give RWTS time
to decode one sector before the next arrives. Two interleave tables are
in use:

| Image type | Logical → Physical map (sec 0..15)              |
|-----------|--------------------------------------------------|
| `.dsk` (DOS 3.3) | `00 07 0E 06 0D 05 0C 04 0B 03 0A 02 09 01 08 0F` |
| `.po`  (ProDOS)  | `00 08 01 09 02 0A 03 0B 04 0C 05 0D 06 0E 07 0F` |

The host (SPI master in our FPGA system) is responsible for applying the
correct mapping when nibblising image data.

### 4.2 Volume Number

A whole-disk byte (`$00`–`$FE`) written into every address field. The
canonical DOS 3.3 default is `$FE` (the sentinel volume used by all
emulator references). RWTS verifies the volume on every sector.

---

## 5. Software Data Rate

At 1.0 MHz CPU clock:

| Event                       | Time     | CPU cycles | Notes                          |
|-----------------------------|----------|------------|--------------------------------|
| Bit cell                    | 4 µs     | 4          | 250 kbit/s raw                 |
| Disk byte (nibble)          | 32 µs    | 32         | 8 bit cells, MSB-first         |
| Sector data field (343 B)   | 10.98 ms | 10,976     | Read inside a tight poll loop  |
| Whole track read (~6.6 KB)  | 213 ms   | ~213,000   | ~1.07 revolutions              |
| Single-revolution period    | 200 ms   | 200,000    | 300 RPM                        |
| Seek (adjacent track)       | ~12 ms   | 12,000     | Stepper settling               |
| Boot-to-`JMP $0801`         | ~1.2 s   | —          | PROM + multi-sector loader     |

The RWTS read-byte poll loop is exactly 17 µs in the worst case
(`LDA $C0sC ; BPL`), which guarantees that the bit-7 transition is sampled
inside the 32 µs nibble window even on the slowest 6502 instruction. Any
implementation that cannot guarantee a fresh nibble at `$C0sC` every
32 µs will produce CRC failures on the next address-field decode.

---

## 6. Boot PROM (`$Cs00` — Canonical Wozniak)

The Disk II PROM is a **multi-sector loader**, not a single-sector loader
as occasionally documented. The first 256 bytes occupy `$C600`–`$C6FF`
when slot 6 is selected. Authoritative byte listing
(from `disc_drive.c::disk_drive_fw[]`):

```
A2 20 A0 00 A2 03 86 3C 8A 0A 24 3C F0 10 05 3C
49 FF 29 7E B0 08 4A D0 FB 98 9D 56 03 C8 E8 10
E5 20 58 FF BA BD 00 01 0A 0A 0A 0A 85 2B AA BD
8E C0 BD 8C C0 BD 8A C0 BD 89 C0 A0 50 BD 80 C0
98 29 03 0A 05 2B AA BD 81 C0 A9 56 20 A8 FC 88
10 EB 85 26 85 3D 85 41 A9 08 85 27 18 08 BD 8C
C0 10 FB 49 D5 D0 F7 BD 8C C0 10 FB C9 AA D0 F3
EA BD 8C C0 10 FB C9 96 F0 09 28 90 DF 49 AD F0
25 D0 D9 A0 03 85 40 BD 8C C0 10 FB 2A 85 3C BD
8C C0 10 FB 25 3C 88 D0 EC 28 C5 3D D0 BE A5 40
C5 41 D0 B8 B0 B7 A0 56 84 3C BC 8C C0 10 FB 59
D6 02 A4 3C 88 99 00 03 D0 EE 84 3C BC 8C C0 10
FB 59 D6 02 A4 3C 91 26 C8 D0 EF BC 8C C0 10 FB
59 D6 02 D0 87 A0 00 A2 56 CA 30 FB B1 26 5E 00
03 2A 5E 00 03 2A 91 26 C8 D0 EE E6 27 E6 3D A5
3D CD 00 08 A6 2B 90 DB 4C 01 08 00 00 00 00 00
```

Behavior:

1. `$Cs00..$Cs1F`: build a header at `$0356..$037A` containing slot
   number and a small jump table; arm the stepper to track 0 by stepping
   phase 0 → phase 3 → phase 2 → phase 1 → phase 0 with delays.
2. `$Cs26`: read track 0 sector 0 into `$0800`. The 6-and-2 decoder is
   in-PROM (the `D5 AA 96` / `D5 AA AD` framing logic).
3. After loading T0S0 the PROM reads the byte at `$0800` as **total
   sector count N**, then loops at `$C6EB..$C6F8`:
   - `INC $27` (advance destination page)
   - `INC $3D` (advance wanted sector)
   - `LDA $3D ; CMP $0800` — exit when wanted sector equals stop count
   - Loads sectors into `$0900`, `$0A00`, … until `$3D == ($0800)`.
4. `JMP $0801` — first byte after the stop count is the loaded
   program's entry point.

Implication: the byte at `$0800` is **data, not code** — it must be
marked as such when disassembling the loaded image.

PROM-set zero-page state on entry to `$0801`:

| Address | Value        | Purpose                  |
|---------|--------------|--------------------------|
| `$2B`   | slot × `$10` | Slot index used by RWTS  |
| `$26/27`| `$0800`      | Initial destination ptr  |
| `$3D`   | 0            | Wanted sector            |
| `$41`   | 0            | Wanted track             |
| `$0800` | N            | Total sectors loaded     |

The pristine PROM is required for hardware compatibility because many
games and copy-protected loaders read this code area and patch into it.

---

## 7. Standard Boot Sequence (Cold-Start, Slot 6)

1. Power-on / `$C600` jump from monitor.
2. Drive 1 selected, motor on, head stepped to track 0.
3. PROM reads T0S0 into `$0800`.
4. PROM reads `$0800` to learn `N` (typical values: 1 for short
   loaders, 9 for DOS 3.3 boot1, 0x18 for ProDOS RDOS).
5. PROM loads sectors 1..(N−1) of T0 sequentially into `$0900`, `$0A00`,
   ..., `$0800 + N*$100 − 1`.
6. PROM `JMP $0801` — control passes to the loaded stage-1.

DOS 3.3's stage-1 (`$0801`+) reads the rest of DOS off T0S2..T2S?,
relocates it to `$9D00`, then jumps to `RWTS`. ProDOS's stage-1 reads
the volume directory off track 0 and loads `PRODOS` from blocks 2..7.

---

## 8. Slot-6 Address Map Summary

For convenience, with slot = 6 → `s = $E`:

| Address  | Read/Write | Mnemonic   | Purpose                          |
|----------|------------|------------|----------------------------------|
| `$C0E0`  | any access | PHASE0OFF  | Stepper phase 0 off              |
| `$C0E1`  | any access | PHASE0ON   | Stepper phase 0 on               |
| `$C0E2`  | any access | PHASE1OFF  | Stepper phase 1 off              |
| `$C0E3`  | any access | PHASE1ON   | Stepper phase 1 on               |
| `$C0E4`  | any access | PHASE2OFF  | Stepper phase 2 off              |
| `$C0E5`  | any access | PHASE2ON   | Stepper phase 2 on               |
| `$C0E6`  | any access | PHASE3OFF  | Stepper phase 3 off              |
| `$C0E7`  | any access | PHASE3ON   | Stepper phase 3 on               |
| `$C0E8`  | any access | MOTOROFF   | Drive motor off                  |
| `$C0E9`  | any access | MOTORON    | Drive motor on                   |
| `$C0EA`  | any access | DRV1SELECT | Select drive 1                   |
| `$C0EB`  | any access | DRV2SELECT | Select drive 2                   |
| `$C0EC`  | R/W        | Q6L        | Data shift register / write byte |
| `$C0ED`  | R/W        | Q6H        | Write-latch load / status read   |
| `$C0EE`  | any access | Q7L        | Set read mode                    |
| `$C0EF`  | any access | Q7H        | Set write mode                   |
| `$C600`–`$C6FF` | R    | BOOT PROM  | 256-byte boot ROM (slot 6 only)  |

---

## 9. Known Quirks & Software Conventions

1. **Boot PROM count byte**: As documented above, `$0800` is data on
   first load. Software loaders that *overwrite* `$0800` after stage-1
   takes control can re-use the location for code.
2. **Phase pulse timing**: RWTS uses unrolled NOP delays between phase
   pulses; some games (e.g. Locksmith-protected titles) use shorter
   delays and rely on stepper momentum. Half-track and quarter-track
   reads (asserting two adjacent phases simultaneously) are used by
   copy-protection schemes to read between standard tracks.
3. **Spin-up wait**: A read attempted before the motor reaches stable
   speed produces invalid data — most code waits ~150 ms.
4. **Self-sync recognition**: RWTS distinguishes self-sync `$FF` from
   data `$FF` by counting the inter-byte zero-fill — the shift register
   stays in "no data ready" state during the extra zero bits.
5. **Q6/Q7 race**: Reading `$C0sD` in read mode (Q7=0) returns
   write-protect status in bit 7; in write mode it advances the
   write-shifter without latching, producing garbage. Some games
   intentionally do this to insert known bit patterns.
6. **No interrupt**: The Disk II generates no IRQ. All synchronization
   is by polling the shift-register MSB at `$C0sC`.

---

## 10. References

- Worth & Lechner, *Beneath Apple DOS*, Quality Software, 1981.
- *Apple II Reference Manual*, Apple Computer Inc., 1979.
- *Apple IIe Technical Reference Manual*, Apple Computer Inc., 1985,
  chapter on the Disk II Interface Card.
- *Understanding the Apple IIe*, Jim Sather, Quality Software, 1985,
  chapter 9 (Disk II).
- IWM specification (later Apple internal: relevant for `$C0E0..$C0EF`
  semantic compatibility with the IIc/IIgs onboard controller).
- Personal Apple II reverse-engineering notes for the PROM
  multi-sector-loader sequence (see [`docs/docs_design/`](../docs_design/)
  cross-references).
- Reference C emulator: [`rtl_archive/disk_drive/disc_drive.c`](../../rtl_archive/disk_drive/disc_drive.c).

