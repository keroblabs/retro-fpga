# Apple II / IIGS Memory Controller — RTL Design Document

**Target RTL file:** `rtl/apple2_memory.v`
**Scope:** Memory controller only — CPU address translation, video DMA
addressing, SDRAM / ROM / I/O chip selects, the CPU read cache, and the
on-chip bootrom (256 B BRAM).
**Out of scope:** video pixel generator, soft-switch register file, SDRAM PHY,
CPU core. Those are implemented as separate modules and only interface with
this block via the ports described in §3.
**Sources:**
- [apple2-memory-reference.md](../docs_architecture/apple2-memory-reference.md)
- [apple2gs-super-hires-reference.md](../docs_architecture/apple2gs-super-hires-reference.md)
- [apple2-standard-video-reference.md](../docs_architecture/apple2-standard-video-reference.md)
- [soft-switches-reformatted.md](../docs_architecture/soft-switches-reformatted.md)
- [bootrom_space.v](../../rtl_archive/bootrom_space.v) (bootrom archive baseline)

---

## 1. Overview

`apple2_memory` is the sole owner of the SDRAM bus from the point of view of
the Apple II emulation. Every cycle of `cpu_clk` is time-division-multiplexed
into two phases:

| `cpu_clk` phase | Owner       | Purpose                                |
|:---------------:|-------------|----------------------------------------|
| LOW             | Video DMA   | Refill scan-line FIFO in video generator |
| HIGH            | CPU         | Serve CPU reads / writes (cache assisted) |

The controller must:

1. Translate the CPU's 24-bit logical address into a 24-bit SDRAM
   physical address, honouring every Apple IIe banking rule plus the IIGS
   extensions (SHADOW, BANK_SEL, LC, BOOTROM, ROMWRT).
2. Produce the correct chip-select (`cs_rom`, `cs_C0XX`, or implicit SDRAM)
   and route read data back to `cpu_dout` from ROM / I/O / SDRAM.
3. During the video slot, generate a 24-bit physical address for the pixel
   data currently demanded by the video generator, following the Apple IIe
   scan-line formulas and the IIGS Super Hi-Res linear layout. SCB and
   palette data are **not** fetched by this module — the video generator
   maintains local BRAM copies via CPU write snooping (see §9.5).
4. Perform the **A0↔A16 address shuffle** for accesses that fall in banks
   `$00`/`$01` so that one 32-bit SDRAM word contains two consecutive pairs
   of {MAIN, AUX} bytes — cutting video bandwidth in half.
5. Hold a small direct-mapped read cache on the CPU port so that sequential
   fetches reuse the 32-bit SDRAM word already returned.

The module preserves the port list in `apple2-memory-specification.txt §2`
verbatim (with the exception of `cs_rom` and `rom_rdata`, which are now
internal — see §18); no other port is added or removed. Internal structure
is organised as a set of cooperating sub-modules (§4) so that each
concern can be reviewed, lint-cleaned and verified in isolation.

---

## 2. Design Goals and Non-Goals

### Goals
- Bit-exact Apple IIe banking (RAMRD, RAMWRT, ALTZP, 80STORE + PAGE2 + HIRES,
  INTCXROM, INTC3ROM, LC bank / LC read / LC write) for every CPU address in
  `$000000`–`$00FFFF`.
- IIGS extensions for banks `$02`–`$FF`: a flat SDRAM image with BANK_SEL
  auxiliary bank override, SHADOW snoop hooks, and the BOOTROM overlay on
  `$F0`–`$FF`.
- Deterministic, single-cycle latency for CPU-cache hits; pipelined refill
  for cache misses without losing the current video slot.
- `verilator --lint-only -Wall` clean.
- No behavioural dependence on power-on state of SDRAM contents.

### Non-Goals
- No soft-switch latches are implemented here — all `SW_*` signals are inputs.
- No video pixel generation (dot clock, VGA sync, colour decode) — the
  module only places bytes on `video_data_out` in the layout the generator
  expects.
- No CPU-core-side bus handshake beyond `cpu_rw`; the controller assumes the
  CPU honours the `cpu_clk`-gated bus ownership contract.
- No SDRAM refresh scheduling — delegated to the SDRAM controller.

---

## 3. Top-Level Port Contract

The port list is fixed by the specification. The functional contract each
port must satisfy:

### 3.1 Clock and reset
- `clk` — 100.7 MHz system / SDRAM clock. All flip-flops clock off this edge.
- `reset_n` — synchronous-deassert, active-low global reset. Clears the CPU
  cache valid bits and the video FIFO arbitration counters.
- `cpu_clk` — half-period equal to one full CPU bus cycle. Used *only* as a
  phase indicator for arbitration (§5). It is **not** a second clock domain:
  `cpu_clk` is treated as synchronous data.

### 3.2 CPU bus
- `cpu_addr[23:0]` stable across one full `cpu_clk` cycle.
- `cpu_rw` — `1` = read, `0` = write. Writes are always one byte.
- `cpu_din[7:0]` — CPU write data, valid in the CPU slot when `cpu_rw=0`.
- `cpu_dout[7:0]` — combinational read mux driven from (a) cache word (SDRAM)
  or (b) internal `rom_rdata` from the `bootrom` sub-module (§18)
  when `cs_rom=1` or (c) `io_rdata` when `cs_C0XX=1`.
  Valid during `cpu_clk=1`.
- `mem_ready` — output, active-high. Indicates that the CPU is free to
  advance to the next bus cycle (cache-hit read available on `cpu_dout`,
  or the outstanding CPU SDRAM transaction — read *or* write — has
  completed). When low, the CPU core must hold its state (stall).
  De-asserts on any CPU SDRAM read miss or write; re-asserts once
  `mem_done` returns the completion pulse. I/O accesses and cache-hit
  reads never de-assert `mem_ready`.

### 3.3 SDRAM bus
- `mem_addr[23:0]` — physical address after the A0↔A16 shuffle (§6).
- `mem_rd`, `mem_wr` — single-clock pulses, mutually exclusive, issued only
  in the active slot's turn.
- `mem_rdata[31:0]`, `mem_done` — returned on a future clock edge;
  `mem_done` is a one-shot pulse aligned with the completion of any
  SDRAM transaction (read *or* write). `mem_rdata` is only meaningful
  when the completed transaction was a read.
- `mem_wdata[7:0]` — byte written; SDRAM controller is responsible for byte
  masking within the 32-bit word.
- `bus_slack_cycles[7:0]`, `bus_overrun`, `bus_overrun_clr` —
  bus-headroom telemetry, see §5.5.

### 3.4 Chip selects and auxiliary buses
- `cs_rom` — internal signal indicating the CPU fetch targets the bootrom
  overlay image (see §7.4, §18). Because the bootrom is now instantiated
  inside `apple2_memory`, `cs_rom` no longer appears on the top-level port
  list; `rom_rdata` is generated internally by the `bootrom`
  sub-module (§18).
- `cs_C0XX = 1` when `cpu_addr[23:8] == 16'h00C0` — the I/O page is always
  I/O, never RAM or ROM (per [apple2-memory-reference.md §6](../docs_architecture/apple2-memory-reference.md)).
- `io_rdata` supplies the read byte when `cs_C0XX` is active.
- `io_wdata` is driven externally; the memory controller does not write it.

### 3.5 Video bus
- `video_data_req` — FIFO back-pressure. When high, the controller may grant
  the next video slot.
- `v_scan_line[8:0]` — current VGA scan line, 0–524.
- `v_blanking` — input, active-high. Asserted by the video generator during
  vertical blanking intervals (VGA lines 0–39 and 440–479). While asserted
  the arbiter suppresses all video DMA requests; any in-flight SDRAM read
  is drained and discarded. This is derived from `v_scan_line` in the video
  generator and presented as an explicit port rather than being re-decoded
  internally, keeping the arbiter free of VGA timing constants.
- `video_data_out[31:0]` — pixel / text data bytes (legacy modes and SHR
  pixel fetch). In all modes this carries raw pixel data only; SCB and
  palette bytes are never placed here (they are maintained by the video
  generator via CPU write snooping — see §9.5).
- `video_data_valid` — rising edge latches `video_data_out` into the video
  FIFO.
- `video_char_line[2:0]` — character-row bits for text / LoRes (see §8.1).
- `SW_HIRES_out`, `SW_TEXT_out` — post-mixed-mode overrides: the controller
  forces TEXT=1 and HIRES=0 for VGA lines that fall in the MIXED text band.

### 3.6 Soft switches
All `SW_*` inputs are presented in steady state by the external soft-switch
module. The controller never modifies them; it treats them as combinational
inputs with the semantics given in
[soft-switches-reformatted.md](../docs_architecture/soft-switches-reformatted.md).

---

## 4. Internal Module Hierarchy

The file `apple2_memory.v` wires six sub-modules plus a thin top-level
wrapper. Each sub-module has its own file under
`rtl/mmu/` and can be lint- and sim-tested standalone.

```
apple2_memory
├── mmu_cpu_xlate.v      § 7   CPU address → physical + CS decode
├── mmu_video_addr.v     § 8   Scan-line → video physical address (legacy)
├── mmu_shr_sequencer.v  § 9   IIGS SHR pixel-only address sequencer
├── mmu_arbiter.v        § 5   cpu_clk-phased bus ownership FSM
├── mmu_addr_shuffle.v   § 6   A0↔A16 shuffle for banks $00/$01
├── mmu_cpu_cache.v      § 10  direct-mapped 32-bit read cache (CPU side)
└── bootrom.v            § 18  256 B on-chip boot ROM (BRAM)
```

Signal flow:

```
                        +-----------------+
                        |  mmu_cpu_xlate  |
  cpu_addr/rw --------->|                 |---> cpu_phys_addr[23:0]
  SW_* (banking)  ----->|                 |---> cs_rom (internal), cs_C0XX
                        |                 |---> aux_sel (bank $01)
                        +-----------------+
                              |
                    +---------+----------+
                    |                    |
                    v                    v
              +-----------+    +-----------------+
              |  bootrom  |    |  mmu_cpu_cache  |
              |           |    |                 |
              +-----------+    +-----------------+
                    |                    |
                    v                    v
              rom_rdata           +---------------+
                    +------------>| mmu_arbiter   |<-- cpu_clk
                                  |               |
                                                     |               |
                        +------------------+         |               |
  v_scan_line,  ------->|  mmu_video_addr  |-------->|               |
  SW_PAGE2/HIRES/TEXT   +------------------+         |               |
                                                     |               |
                        +------------------+         |               |
  v_scan_line,  ------->| mmu_shr_sequencer|-------->|               |
  SW_SHR, SHADOW        +------------------+         |               |
                                                     +-------+-------+
                                                             |
                                                             v
                                                     +-----------------+
                                                     | mmu_addr_shuffle|
                                                     +-----------------+
                                                             |
                                                             v
                                                          mem_addr
```

All sub-modules are purely Verilog-2001, no SystemVerilog constructs, no
synthesis-only attributes — consistent with the existing RTL codebase.

---

## 5. Bus Arbitration — `mmu_arbiter`

### 5.1 Contract
- While `cpu_clk=0`: video owns the SDRAM bus.
  * The arbiter issues `mem_rd` for the next video address if and only if
    `video_data_req=1` **and** the SHR/legacy sequencer signals a pending
    fetch.
  * When `mem_done` returns, the 32-bit word is driven onto
    `video_data_out` and `video_data_valid` pulses for one `clk`.
- While `cpu_clk=1`: CPU owns the SDRAM bus.
  * If the CPU request hits the cache the CPU is served combinationally in
    the same slot; no SDRAM command is issued.
  * On a miss, `mem_rd`/`mem_wr` is issued; `cpu_dout` latches from
    `mem_rdata` when `mem_done` arrives (which may fall in the
    following video slot — that's fine; the cache controller captures it).
  * On a write, `mem_wr` pulses once in the CPU slot; the arbiter holds
    `cpu_busy` high until `mem_done` returns so `mem_ready` stalls the
    CPU across the full SDRAM write latency.  The line is invalidated
    in the cache.

### 5.2 Phase edges
- A `cpu_clk` falling edge is the *start* of a video slot: clear any stale
  CPU command, present the video address, sample `video_data_req`.
- A `cpu_clk` rising edge is the *start* of a CPU slot: present the CPU
  physical address to the cache; if miss, issue SDRAM command.

### 5.3 In-flight data return
Because the SDRAM round-trip (~10 clocks) may straddle the `cpu_clk` edge,
the arbiter tags each outstanding request with
`slot_id ∈ {CPU_RD, CPU_WR, VIDEO}`. The returned `mem_done` pulse (and
`mem_rdata` when applicable) is routed by the tag, never by the current
`cpu_clk` value. `mem_rdata_valid_cpu` (internal, feeds the cache fill)
only pulses when the completed transaction was a CPU read; `cpu_busy`
(internal, drives `mem_ready`) covers both CPU flavours. This matches
the pattern used in the SDRAM timing analysis (see §13).

### 5.4 Refresh
The SDRAM controller owns refresh. The arbiter exposes an optional
`dma_idle` hint (high when no slot wants the bus) that the SDRAM block may
use to schedule auto-refresh; it is not required for correctness because
the video/CPU budgets leave ≥60% of slots idle (see §13 timing
budgets).

### 5.5 Bus-headroom telemetry

Exposed on `apple2_memory` (forwarded from `mmu_arbiter`) and re-exposed
on `apple2_top`:

| Signal              | Dir | Width | Description                                                     |
|---------------------|-----|-------|-----------------------------------------------------------------|
| `bus_slack_cycles`  | out | 8     | Number of `clk`s during the previous full `cpu_clk` period in which `dma_idle` was high. Saturates at `8'hFF`. Refreshed on every `cpu_clk` rising edge. |
| `bus_overrun`       | out | 1     | Sticky. Set when a slot start finds a same-class transaction still in flight *and* that slot actually needed the bus (CPU slot with `cpu_rd_req`/`cpu_wr_req`, or video slot outside `v_blanking`). |
| `bus_overrun_clr`   | in  | 1     | Write-1-clear pulse. On a coincident set-edge the set wins (standard sticky-error-bit semantics). Also cleared by `reset_n`. |

Intended use: an external clock-control block that raises `cpu_clk`
when `SW_CPU_SPEED` is asserted reads `bus_slack_cycles` to decide the
safe maximum `cpu_clk` frequency, and monitors `bus_overrun` as a
hard "back off" signal.  The measurement is purely observational — the
arbiter does not use these signals internally.

---

## 6. Address Shuffle — `mmu_addr_shuffle`

The shuffle is the heart of the bandwidth optimisation. It is applied
to any access whose bank falls into one of the two **shuffle windows**:

| Window | Bank pair | High-address match | Active when |
|--------|-----------|---------------------|-------------|
| Main IIe image | `$00` / `$01` | `addr[23:17] == 7'b0000000` | Always |
| IIGS slow-RAM mirror | `$E0` / `$E1` | `addr[23:17] == 7'b1110000` | Legacy modes only (`SW_SHR = 0`) |

For any address in an active shuffle window the output bits are:

```
    input  : A23 A22 A21 A20 A19 A18 A17 A16 A15 A14 A13 A12 A11 A10 A9 A8 A7 A6 A5 A4 A3 A2 A1 A0
    output : A23 A22 A21 A20 A19 A18 A17 A15 A14 A13 A12 A11 A10 A9  A8 A7 A6 A5 A4 A3 A2 A1 A0 ~A16
```

I.e. A16 is removed from its natural bit position and driven (inverted)
into bit 0, while every bit A15..A0 shifts up by one.  Every other bank
(`$02–$DF`, `$E2–$FF`) passes through unchanged.

### 6.1 Why `$E0`/`$E1` are included — legacy modes

In legacy Apple IIe modes, the IIGS slow-RAM mirror at `$E0`/`$E1` holds
the same MAIN/AUX byte-pair layout as `$00`/`$01`.  When SHADOW is
disabled the video DMA reads from `$E0`/`$E1` (see §7.5.1) and still
expects the four-byte SDRAM word to come back as
`{ MAIN[n+1], AUX[n+1], MAIN[n], AUX[n] }`.  For that to work the CPU
must be writing into the same shuffled SDRAM layout when it stores to
`$E0`/`$E1` in 65816-native mode — therefore the shuffle must apply to
CPU writes and reads of `$E0`/`$E1` in legacy mode.

### 6.2 Why the `$E0`/`$E1` shuffle is disabled in SHR mode

Super Hi-Res pixel data is stored **linearly** in a single bank (`$E1`,
or `$01` when shadow is enabled).  If the MAIN/AUX interleaving shuffle
were active, each 32-bit SDRAM read would return only **2 useful SHR
bytes** (the other 2 bytes belong to the companion bank `$E0`), requiring
80 reads per Apple line to fetch 160 bytes of pixel data — exceeding the
40 video-slot budget.

With the shuffle disabled, a 32-bit SDRAM read returns **4 consecutive
SHR bytes**, keeping the fetch count at 40 reads per line.

The `mmu_addr_shuffle` module therefore accepts a `disable_e0e1` input.
When `SW_SHR = 1`:

- **CPU path**: `$E0`/`$E1` accesses pass through un-shuffled so the CPU
  writes linear SHR pixel data at the physical addresses the video DMA
  will later read.  `$00`/`$01` accesses (code, stack, IIe data) remain
  shuffled as usual.
- **Video DMA path**: the shuffle is bypassed entirely (the SHR
  sequencer generates addresses that are already correct).

### 6.3 On-the-fly switching

The shuffle is a pure-combinational function — no pipeline stages, no
internal state.  Toggling `SW_SHR` takes effect on the very next
clock edge.  The CPU cache is invalidated on any `SW_SHR` transition
(§10.4) so there is no stale-tag risk from the changed address
transform.

#### 6.3.1 SDRAM layout discontinuity in `$E0`/`$E1`

Toggling `SW_SHR` changes the physical SDRAM address for every logical
`$E0`/`$E1` byte.  The shuffle moves A16 (the bit that distinguishes
`$E0` from `$E1`) into bit 0 (inverted) and shifts A15..A0 up by one.
For example:

| Logical address | Physical (shuffle ON, `SW_SHR=0`) | Physical (shuffle OFF, `SW_SHR=1`) |
|-----------------|-----------------------------------|------------------------------------|
| `$E1_2000`      | `$E0_4000`                        | `$E1_2000`                         |
| `$E0_2000`      | `$E0_4001`                        | `$E0_2000`                         |

Consequence: **any data written to `$E0`/`$E1` under one shuffle mode
is at the wrong physical address when read under the other mode.**  This
is intentional and acceptable because:

1. **`$00`/`$01` is unaffected** — the shuffle for those banks is always
   active, so code, stack, and IIe banking data remain at stable
   physical addresses regardless of `SW_SHR`.
2. **Display buffers are reprogrammed on a mode switch.** A transition
   from IIe to SHR (or vice versa) is a wholesale video reconfiguration;
   software writes an entirely new pixel/SCB/palette image to `$E1`
   before enabling SHR mode.  The old IIe-mode data in `$E0`/`$E1` is
   irrelevant — it gets overwritten.
3. **No software uses `$E0`/`$E1` for general-purpose storage.** On a
   real Apple IIGS these banks are slow RAM (1 MHz); they are exclusively
   the VGC display domain.  No known Apple IIGS software stores
   non-display data in `$E0`/`$E1` and reads it back across a mode
   switch.

**Known limitation:** if software hypothetically writes non-display data
to `$E0`/`$E1` under one `SW_SHR` setting and reads it back under the
other, the returned data will be corrupt.  This is an accepted trade-off
— it does not affect any real Apple IIe or IIGS software.

Consequence for SDRAM layout:

```
    physical byte 4k+0  <- logical { AUX=bank$01, offset 2k+0 }
    physical byte 4k+1  <- logical { MAIN=bank$00, offset 2k+0 }
    physical byte 4k+2  <- logical { AUX=bank$01, offset 2k+1 }
    physical byte 4k+3  <- logical { MAIN=bank$00, offset 2k+1 }
```

A 32-bit SDRAM read at a shuffled address therefore returns four bytes
arranged as `{ MAIN[n+1], AUX[n+1], MAIN[n], AUX[n] }` = the exact quad
the 560×192 HIRES / DHIRES video path consumes per dot-octet. The video
generator can shift this word out without re-ordering.

The shuffle is a pure-combinational function of its inputs; the sub-module
is a one-liner:

```verilog
wire in_00_01 = (in[23:17] == 7'b0000000);
wire in_E0_E1 = (in[23:17] == 7'b1110000) & ~disable_e0e1;
wire shuffle  = in_00_01 | in_E0_E1;
assign out[23:17] = in[23:17];
assign out[16:1]  = shuffle ? in[15:0] : in[16:1];
assign out[0]     = shuffle ? ~in[16]  : in[0];
```

The shuffle is applied **once**, at the very last stage before `mem_addr`,
so it operates uniformly on CPU and video addresses. SDRAM writes from the
CPU go through the same shuffle so MAIN/AUX writes land on the correct byte.

> **Departure from archive baseline:** The archive RTL
> (`rtl_archive/apple2_mmu.v`) does **not** implement this shuffle. Instead
> it issues two separate SDRAM reads per dot-octet (one AUX, one MAIN) and
> interleaves the results in registers. The A0↔A16 shuffle is a new
> optimisation that halves video DMA bandwidth by packing both banks into a
> single 32-bit word, at the cost of requiring the SDRAM image to be
> pre-shuffled at load time.

---

## 7. CPU Address Translation — `mmu_cpu_xlate`

Translation produces three outputs:

| Output           | Width | Meaning                                            |
|------------------|:-----:|----------------------------------------------------|
| `cpu_phys_addr`  | 24    | Pre-shuffle physical address into SDRAM            |
| `aux_sel`        | 1     | `1` → this CPU access resolves to the AUX bank ($01) |
| `cs_rom`         | 1     | Fetch from bootrom overlay (see §7.4)              |
| `cs_C0XX`        | 1     | `cpu_addr[23:8] == 16'h00C0`                       |

`aux_sel` is folded into `cpu_phys_addr[16]` (i.e. `phys_addr[16] = aux_sel`)
prior to the shuffle; it is exported only for diagnostics.

### 7.1 Banks `$00`/`$01` — Apple IIe banking

For any access with `cpu_addr[23:16] == 8'h00`, translation follows the
decision table from [apple2-memory-reference.md §5](../docs_architecture/apple2-memory-reference.md).
Split by address range:

| CPU address range | Read aux? | Write aux? | Notes                               |
|-------------------|-----------|-----------|--------------------------------------|
| `$0000`–`$01FF`   | SW_ALTZP  | SW_ALTZP  | ZP + stack                           |
| `$0200`–`$03FF`   | SW_RAMRD  | SW_RAMWRT |                                      |
| `$0400`–`$07FF`   | see §7.2  | see §7.2  | Text/LoRes page 1                    |
| `$0800`–`$1FFF`   | SW_RAMRD  | SW_RAMWRT |                                      |
| `$2000`–`$3FFF`   | see §7.2  | see §7.2  | HiRes page 1                         |
| `$4000`–`$BFFF`   | SW_RAMRD  | SW_RAMWRT |                                      |
| `$C000`–`$C0FF`   | —         | —         | drives `cs_C0XX`; SDRAM not accessed |
| `$C100`–`$CFFF`   | see §7.3  | ROM: no-op unless SW_ROMWRT |                |
| `$D000`–`$DFFF`   | see §7.4  | see §7.4  | LC window (bank 1 / bank 2)          |
| `$E000`–`$FFFF`   | see §7.4  | see §7.4  | LC shared window                     |

### 7.2 80STORE override

For `$0400`–`$07FF`:
```
aux_read  = SW_80STORE ? SW_PAGE2 : SW_RAMRD
aux_write = SW_80STORE ? SW_PAGE2 : SW_RAMWRT
```
For `$2000`–`$3FFF`:
```
override  = SW_80STORE & SW_HIRES
aux_read  = override ? SW_PAGE2 : SW_RAMRD
aux_write = override ? SW_PAGE2 : SW_RAMWRT
```

`aux_read` selects the AUX bank when `cpu_rw=1`, `aux_write` when
`cpu_rw=0`. This exactly reproduces the IIe matrix in
[apple2-memory-reference.md §3.6](../docs_architecture/apple2-memory-reference.md).

### 7.3 `$C100`–`$CFFF` — Cx / C3 ROM routing

- `$C100`–`$C2FF`, `$C400`–`$CFFF`:
  - `SW_INTCXROM=1` → system ROM from bank `$FF` at `$FF_Cxxx`
    (`cs_rom=1`; see §17).
  - `SW_INTCXROM=0` → slot ROM from bank `$F0` per the slot mapping
    in §16.
- `$C300`–`$C3FF`:
  - `(SW_INTCXROM | SW_INTC3ROM) = 1` → system ROM from bank `$FF`
    at `$FF_C3xx` (`cs_rom=1`; see §17).
  - Else → slot 3 ROM from bank `$F0` per §16.
- Writes to `$C100`–`$CFFF` are discarded unless `SW_ROMWRT=1`; with
  `SW_ROMWRT=1` the write is routed to SDRAM at `$00Cxxx` irrespective of
  the read routing (classic Apple IIe ROM-write debug trick).

### 7.4 `$D000`–`$FFFF` — Language Card

The CPU-visible state is supplied as three inputs (`SW_LCRAM`, `SW_LCBNK2`,
`SW_LCWRT`) produced by the external soft-switch module that implements
the two-access arming rule. The controller is purely combinational on them.

Read path:
```
lc_ram_read = SW_LCRAM
addr_in_D0  = (cpu_addr[15:12] == 4'hD)
ram_bank1   = addr_in_D0 ?  SW_LCBNK2 ? 0 : 1 : 1   // only $D000–$DFFF is banked
aux_read    = SW_ALTZP
```

When `lc_ram_read=1`, the physical SDRAM address is built as:

```
phys[15:12] = SW_LCBNK2 & addr_in_D0 ? 4'hC : cpu_addr[15:12]   // bank 2 overlay at $C000-$CFFF of the LC RAM image
phys[11:0]  = cpu_addr[11:0]
phys[16]    = SW_ALTZP       // MAIN vs AUX LC image
phys[23:17] = 7'b0000000
```

(The LC Bank-2 $D000 image is stored at physical `$00C000`–`$00CFFF` of
bank 0/1; physical `$00C0xx` is *never* accessed via this path because the
CPU's raw `$C0xx` always short-circuits to `cs_C0XX`.)

When `lc_ram_read=0`, `cs_rom=1` and the data is fetched from `rom_rdata`
(sourced from bank `$FF` at `$FF_xxxx`; see §17).

Write path:
- If `SW_LCWRT=1`: same physical address as above, routed to SDRAM write.
- Else: the write is discarded (no `mem_wr`, no `cs_rom`).

### 7.5 Banks `$02`–`$EF` — flat IIGS RAM

For `cpu_addr[23:16]` in `$02`–`$EF` the translation is a pass-through:
`cpu_phys_addr = cpu_addr`, `aux_sel = 0`, no shuffle will be applied
(§6).

#### 7.5.1 SHADOW register (`$C035`) — video DMA source steering

The SHADOW register (`SW_SHADOW[6:0]`) controls which SDRAM banks the
**video DMA** reads from, and is the key mechanism that avoids implementing
a hardware write-shadow copy engine.

##### Background — real Apple IIGS

On a real Apple IIGS the address space is partitioned into **fast RAM**
(banks `$00`–`$7F`, 2.8 MHz) and **slow RAM** (banks `$E0`/`$E1`,
1.024 MHz, the legacy Apple IIe-speed memory that the VGC can reach).
The Mega II chipset implements *write shadowing*: whenever a shadow
region is enabled, every CPU write that targets the standard Apple IIe
display buffers in `$00`/`$01` is *also* duplicated into the
corresponding offset in `$E0`/`$E1`. The CPU still sees `$00`/`$01` as
fast RAM, but the VGC (which is wired only to slow RAM) automatically
gets a coherent copy in `$E0`/`$E1`. The VGC **always** fetches video
data from `$E0`/`$E1`; the shadow is what makes legacy Apple IIe
software work without modification.

When shadow is *disabled* for a region the duplicate is suppressed, and
the IIGS expects the program (running in 65816 native mode) to write
display data directly into `$E0`/`$E1` with 24-bit addressing.

##### This design — no fast/slow split, no copy engine

This FPGA implementation does **not** have separate fast-RAM and
slow-RAM stores — `$00`/`$01` and `$E0`/`$E1` are just different
windows into the same SDRAM. Because there is no slow-RAM hardware
that the video DMA is forced to read from, we can pick the video DMA
source freely. Two modes are supported:

| Mode | SHADOW bit for region | CPU writes to | Video DMA reads from | Software model |
|------|-----------------------|---------------|----------------------|----------------|
| **Shadow enabled** (`bit = 0`) | `0` | `$00`/`$01` (Apple IIe banking) | `$00`/`$01` (same window) | Apple II / IIe legacy: program writes to `$00`/`$01` and expects the data to also be visible in `$E0`/`$E1`. We *fake* the shadow by pointing the video DMA at `$00`/`$01` directly; `$E0`/`$E1` is left untouched but software sees the screen update as expected. |
| **Shadow disabled** (`bit = 1`) | `1` | `$E0`/`$E1` (65816 24-bit address) | `$E0`/`$E1` | IIGS native mode: software writes pixel data directly to `$E0`/`$E1`; the video DMA fetches from the same window. |

> **Shortcut summary.** When shadow is enabled, we re-point the video
> DMA at `$00`/`$01` rather than maintaining a `$E0`/`$E1` copy. When
> shadow is disabled, both the CPU and the video DMA operate on
> `$E0`/`$E1`. **No write-shadow copy engine is implemented in either
> case** — there is no hardware path that propagates writes between
> the two windows.

Consequences for software:

- Apple II / IIe titles that run with shadowing enabled work without
  modification: their writes to `$00`/`$01` are picked up by the video
  DMA from the same window. `$E0`/`$E1` is **not** kept in sync;
  programs that read back the slow-RAM image while shadow is enabled
  will see stale data.
- IIGS native-mode software that disables shadow must perform all
  video writes to `$E0`/`$E1` itself. Likewise the `$00`/`$01`
  window is **not** kept in sync.

SHADOW bit definitions (active-high = **inhibit** shadowing, matching the
Apple IIGS convention from `$C035`):

| Bit | Area                | Shadow enabled (`0`)          | Shadow disabled (`1`)          |
|:---:|---------------------|-------------------------------|--------------------------------|
| 0   | Text page (`$0400`–`$07FF`) | Video DMA from `$00`/`$01` | Video DMA from `$E0`/`$E1` |
| 1   | HiRes page 1 (`$2000`–`$3FFF`) | Video DMA from `$00`/`$01` | Video DMA from `$E0`/`$E1` |
| 2   | HiRes page 2 (`$4000`–`$5FFF`) | Video DMA from `$00`/`$01` | Video DMA from `$E0`/`$E1` |
| 3   | SHR buffer (`$2000`–`$9FFF`) | Video DMA from `$00`/`$01` | Video DMA from `$E0`/`$E1` |
| 4   | Aux HiRes (`$2000`–`$3FFF` aux) | Video DMA from `$00`/`$01` | Video DMA from `$E0`/`$E1` |
| 5–6 | Reserved            | —                             | —                              |

The video address generators (`mmu_video_addr` in §8 and
`mmu_shr_sequencer` in §9) produce a logical address in bank `$00`/`$01`.
Before that address reaches the shuffle (§6), the arbiter inspects
`SW_SHADOW` and the address range to decide:

```
shadow_active =
    (addr in $0400..$07FF && !SW_SHADOW[0]) ||   // text page
    (addr in $2000..$3FFF && !SW_SHADOW[1]) ||   // hires page 1
    (addr in $4000..$5FFF && !SW_SHADOW[2]) ||   // hires page 2
    (addr in $2000..$9FFF && !SW_SHADOW[3]) ||   // SHR buffer
    (addr in aux $2000..$3FFF && !SW_SHADOW[4]); // aux hires

if (shadow_active)
    video_bank = addr[16] ? 8'h01 : 8'h00;  // read from $00/$01 (shortcut)
else
    video_bank = addr[16] ? 8'hE1 : 8'hE0;  // read from $E0/$E1 (native IIGS path)
```

This logic applies exclusively to the **video DMA path**. CPU reads and
writes always use the address produced by `mmu_cpu_xlate` (§7.1–§7.4)
without any shadow redirection — the CPU writes to `$00`/`$01` and, when
shadow is enabled, the video DMA picks it up from there without a copy.

**Important**: the address shuffle (§6) behaviour depends on the active
video mode:

- **Legacy modes (`SW_SHR = 0`)**: shuffle applies to both `$00`/`$01`
  and `$E0`/`$E1`.  CPU and video DMA addresses in either window
  produce the interleaved MAIN/AUX byte packing.
- **SHR mode (`SW_SHR = 1`)**: the `$E0`/`$E1` shuffle is disabled.
  CPU writes to `$E0`/`$E1` land in linear SDRAM positions, and the
  video DMA reads them back linearly (4 SHR bytes per 32-bit word).
  The `$00`/`$01` shuffle remains active for code, stack, and IIe
  banking data.  **The video DMA path bypasses the shuffle entirely**
  when SHR is active (§6.2).

**SHR + shadow enabled for the SHR buffer**: this configuration (writing
SHR pixel data through IIe banking to `$01` while shadow is enabled) is
**not supported** — the `$00`/`$01` shuffle is always active, so SDRAM
data would be interleaved, but the SHR video DMA expects linear layout.
On a real Apple IIGS this path relies on the Mega II shadow-copy engine
to replicate writes to `$E1`; without a copy engine, the video DMA
cannot see the correct data.  In practice, all IIGS software that uses
SHR disables shadow for the SHR buffer (SHADOW bit 3 = 1).

### 7.6 Banks `$F0`–`$FF` — BOOTROM overlay

- `SW_BOOTROM=1`: any read from `cpu_addr[23:20] == 4'hF` asserts
  `cs_rom` and suppresses the SDRAM request. Writes honour the same
  `SW_ROMWRT` rule as §7.3.
- `SW_BOOTROM=0`: pass-through to SDRAM; `cs_rom=0`.

### 7.7 BANK_SEL (`SW_BANK_SEL[7:0]`)

`SW_BANK_SEL` is an 8-bit aux-bank selector latched by `$C073`. When the
CPU accesses bank `$01` *and* `SW_BANK_SEL != 8'h00`, the physical bank is
replaced:

```
if (cpu_addr[23:16] == 8'h01 && SW_BANK_SEL != 8'h00)
    phys_bank = SW_BANK_SEL;  // physical bank $01–$FF (BANK_SEL $00–$FE → bank $01–$FF)
```

The 8-bit width means a CPU running in 65C02 mode (16-bit addresses, only
bank `$00` and `$01` visible) can page through the entire 16 MB address
space by setting `SW_BANK_SEL` to values `$00`–`$FE`:

| `SW_BANK_SEL` | Physical bank accessed via `$01xxxx` |
|:-------------:|:-------------------------------------:|
| `$00`         | `$01` (native aux, shuffle applies)   |
| `$01`         | `$02`                                 |
| `$02`         | `$03`                                 |
| …             | …                                     |
| `$FE`         | `$FF`                                 |

When `SW_BANK_SEL != 0` the shuffle is disabled for the remapped access
because the effective bank is no longer `$01` (§6 condition
`addr[23:17]==0` is false). When `SW_BANK_SEL == 0` the access stays in
native bank `$01` and the shuffle applies normally.

### 7.8 `cpu_dout` mux

```
cpu_dout =
    cs_rom    ? rom_rdata :    // from internal bootrom BRAM (§18)
    cs_C0XX   ? io_rdata  :
                cache_byte;
```

`rom_rdata` is now produced by the `bootrom` sub-module instantiated
inside `apple2_memory` (§18), not by an external ROM bus.

`cache_byte` is the byte lane of the cached 32-bit word selected by the
two LSBs of the *post-shuffle* physical address (see §10).

### 7.9 SHADOW bit 6 — I/O space remap (not implemented)

On a real Apple IIGS, `SHADOW[6]` (`$C035` bit 6) remaps the I/O decode
space from bank `$00` to bank `$E0`, causing `$00/C000`–`$00/C0FF` to
become LC RAM while I/O moves to `$E0/C000`–`$E0/C0FF`. The archive RTL
(`rtl_archive/apple2_mmu.v`) implements this feature.

**This design does not implement SHADOW bit 6.** The I/O page is
unconditionally decoded at `cpu_addr[23:8] == 16'h00C0`. Rationale:

- The remap is used only by GS/OS and ProDOS 16 in native 65816 mode for
  shadowed I/O, a scenario not required for the initial IIe-compatible
  target.
- Removing the conditional simplifies `cs_C0XX` to a fixed decode and
  avoids a dependency path from `SW_SHADOW` into the chip-select logic.

If SHADOW bit 6 support is needed in the future, add a mux in
`mmu_cpu_xlate` that checks `SW_SHADOW[6]` and redirects the I/O decode
window accordingly (matching the archive implementation).

---

## 8. Legacy Video Addressing — `mmu_video_addr`

`mmu_video_addr` generates the *logical* Apple II video address for the
current fetch, before the shuffle (§6) maps it to SDRAM. The video
generator requests one fetch per byte-quad via `video_data_req`; this
module provides a linear counter that starts at the scan-line base address
and increments by 4 for each granted video slot, stopping at 40 fetches
per line (one scan line of 560 pixels = 40 dot-octets = 40 fetches, each
returning MAIN/AUX × 2 byte-pairs, exactly one line of DHIRES data).

### 8.1 LoRes / Text base

Per the specification:

```
logical_base = { 8'h00,
                 4'b0000,
                 SW_PAGE2, ~SW_PAGE2,
                 v_scan_line[6:4],
                 v_scan_line[8:7], v_scan_line[8:7],
                 3'b000 };
video_char_line = v_scan_line[3:1];
```

### 8.2 HiRes / DHiRes base

```
logical_base = { 8'h00,
                 1'b0,
                 SW_PAGE2, ~SW_PAGE2,
                 v_scan_line[3:1],
                 v_scan_line[6:4],
                 v_scan_line[8:7], v_scan_line[8:7],
                 3'b000 };
video_char_line = 3'b000;
```

### 8.3 Line doubling

`v_scan_line[0]` is deliberately unused so each Apple line maps to two VGA
lines. The byte-counter within the line resets on the *falling edge* of
`v_scan_line[0]` so both VGA passes re-read the same bytes (no single-line
FIFO is required in this controller; an optional FIFO in the video
generator may reduce SDRAM traffic but is not mandated here).

### 8.4 Mixed-mode override

`MIXED` forces TEXT for the last four rows (VGA lines 320–399 under the
2× doubling). The controller re-drives:

```
SW_TEXT_out  = SW_TEXT | (SW_MIXED & in_mixed_text_band);
SW_HIRES_out = SW_HIRES & ~(SW_MIXED & in_mixed_text_band);
```

`in_mixed_text_band` is derived purely from `v_scan_line`.

### 8.5 SHR mode

In SHR mode the sequencer in §9 takes over video address generation. The
data on `video_data_out` is still pixel-only; the video generator obtains
SCB and palette information from its own local BRAM (see §9.5).

---

## 9. IIGS Super Hi-Res Sequencer — `mmu_shr_sequencer`

Super Hi-Res (enabled when the SHR master bit — routed through the
soft-switch block — selects IIGS mode) generates the SDRAM read
addresses for **pixel data only**. SCB and palette data are not fetched
by this module; the video generator maintains its own local copies via
CPU write snooping (§9.5).

Each VGA active line therefore requires exactly **40 SDRAM reads**
(160 bytes of pixel data, 4 bytes per 32-bit word).

### 9.1 Base addresses

IIGS SHR pixel data lives in bank `$E1` (or `$01` when SHADOW is active,
per §7.5.1):

```
pix_base = 24'hE1_2000 + v_apple_line * 160;    // $2000 + L*$A0
v_apple_line = (v_scan_line - 40) >> 1;         // 0..199
```

When the video DMA source is `$00`/`$01` (SHADOW active), the base becomes
`24'h01_2000 + v_apple_line * 160`.  In both cases the SHR video DMA path
**bypasses the address shuffle entirely** (§6.2) — SHR pixel data is
linear, not interleaved MAIN/AUX.  The `$E0`/`$E1` shuffle is also
disabled on the CPU path when `SW_SHR = 1`, so CPU writes to `$E1` land
in the same linear SDRAM layout the video DMA expects.

### 9.2 Scan line boundaries

- VGA lines `0 – 39` and `440 – 479` are vertical border: the sequencer
  issues no fetches; the video generator is expected to output black.
- VGA lines `40 – 439` drive 200 Apple lines × 2. As in §8.3,
  `v_scan_line[0]=0` is the refill line; `=1` is the replay line.

### 9.3 Fetch sequence

The sequencer is a simple linear address counter:

1. On the first video slot of a new Apple line (`v_scan_line[0]=0`),
   present `pix_base` as the video address.
2. On each subsequent granted video slot, increment the address by 4.
3. After 40 fetches (160 bytes), stop until the next Apple line.

All 40 words carry pixel data on `video_data_out`; there are no tag
signals.

### 9.4 SHR ↔ legacy switch

When the external soft-switch block deselects SHR, the sequencer idles and
`mmu_video_addr` takes over for the current scan line. Because the
transition happens at a register write in the CPU slot, the switch is
picked up at the next `cpu_clk` rising edge; the very next video slot
will already use the new source. No flush is required — the video FIFO
is drained and refilled by the generator as a normal mode change.

### 9.5 SCB and palette — video generator responsibility

The memory controller does **not** fetch SCB or palette data from SDRAM.
Instead, the **video generator** maintains local BRAM copies of both,
updated by snooping CPU writes:

| Data           | Size     | BRAM storage                   | Snoop address range                          |
|----------------|----------|--------------------------------|----------------------------------------------|
| SCB            | 200 B    | 200 × 8 bits = 1600 bits       | `$xx9D00`–`$xx9DC7` (bank `$E1` or `$01`)    |
| Palettes       | 512 B    | 16 pal × 16 col × 12 bits = 3072 bits | `$xx9E00`–`$xx9FFF` (bank `$E1` or `$01`) |

Both fit trivially in a single BRAM18 or in distributed RAM.

**CPU write snoop mechanism**: the memory controller already presents
`cpu_addr[23:0]`, `cpu_din[7:0]`, and `cpu_rw` on its ports every CPU
cycle. The video generator taps these signals (directly or via a
dedicated snoop bus) and, when a write targets the SCB or palette
address range in the relevant bank, latches the byte into its local
BRAM. No additional SDRAM bandwidth is consumed.

Consequences:

- The video generator reads the SCB for the current Apple line from its
  local BRAM at the start of each scan line to determine:
  - Resolution (320 / 640) — SCB bit 7
  - Color Fill enable — SCB bit 5
  - Palette index — SCB bits 3–0
  - **Scan-line interrupt** — SCB bit 6: the video generator asserts the
    IRQ directly, removing this responsibility from the memory controller.
- Palette lookup (pixel index → 12-bit RGB) is performed entirely inside
  the video generator from its local BRAM; no SDRAM read is needed.
- The memory controller’s SHR sequencer is reduced to a pure pixel-address
  counter with no state machine for SCB/palette fetch.
- The `scan_line_ctrl` and `palette_ctrl` output ports are **removed**
  from the module interface.

---

## 10. CPU Read Cache — `mmu_cpu_cache`

### 10.1 Shape

A direct-mapped read cache sized exactly **one 32-bit line**. Parameters:

| Parameter     | Value          |
|---------------|----------------|
| Line size     | 32 bits (4 B)  |
| Lines         | 1              |
| Tag width     | 22 bits        |
| Index         | —              |
| Valid bits    | 1              |

Rationale: the purpose of the cache is not to increase hit rate globally
— that is the SDRAM controller's job — but to turn back-to-back byte
fetches within the same 32-bit word into zero-latency hits. A single-line
cache captures the common 6502/65816 pattern (fetch opcode, then operand,
then operand, then next opcode) for code that fits in a 4-byte run.

### 10.2 Lookup

```
tag_hit = valid && (cached_tag == cpu_phys_addr[23:2]);
hit     = tag_hit && cpu_rw;        // writes always miss (write-through)
```

### 10.3 Fill

On miss:
- In the next CPU slot the arbiter issues `mem_rd` at
  `{cpu_phys_addr[23:2], 2'b00}` (post-shuffle).
- When `mem_done` returns (with the CPU-read tag), `cache_word ← mem_rdata`,
  `cached_tag ← cpu_phys_addr[23:2]`, `valid ← 1`, and `cpu_dout` latches
  the correct byte lane `cache_word[8*sel +: 8]` where
  `sel = mem_addr[1:0] /* post-shuffle */`.

### 10.4 Invalidation

- Any CPU write to the cached line invalidates `valid` (write-through).
- Any write to a soft-switch that changes banking (edge-detected on
  `SW_RAMRD/SW_RAMWRT/SW_ALTZP/SW_80STORE/SW_PAGE2/SW_INTCXROM/
  SW_INTC3ROM/SW_LCRAM/SW_LCBNK2/SW_BANK_SEL/SW_BOOTROM/SW_SHR`)
  invalidates the line — because the same logical CPU address may now
  refer to a different physical address. `SW_SHR` is included because
  it changes whether the `$E0`/`$E1` address shuffle is active (§6.2),
  altering the post-shuffle physical address for cached data in those
  banks.
- Reset clears `valid`.

### 10.5 Why the video path does not share this cache

Video fetches are linear and never benefit from re-hitting the same
32-bit word (each quad is consumed once per VGA line). Sharing would only
pollute the CPU's tag. The SDRAM block's internal burst pipelining
(`sdram_timing_analysis_2026-03-26.md`) is what keeps video fetch
efficient; the MMU sub-cache here is CPU-only, as the specification
demands.

---

## 11. Physical Memory Map Summary

After all translation, the SDRAM image used by this design looks like:

| Physical bank | Size  | Contents (as written by CPU)                        |
|---------------|-------|------------------------------------------------------|
| `$00`         | 64 KB | Main 64 KB (including LC RAM images at `$C000–$FFFF` via the Bank-2 trick of §7.4) |
| `$01`         | 64 KB | Aux 64 KB (mirror layout)                            |
| `$02`–`$DF`   | —     | Flat IIGS RAM, `cpu_addr = mem_addr`                 |
| `$E0`         | 64 KB | IIGS slow-RAM mirror of Main (video source when SHADOW disabled) |
| `$E1`         | 64 KB | IIGS slow-RAM mirror of Aux; contains the SHR buffer (`$2000`–`$9FFF`) |
| `$E2`–`$EF`   | —     | Flat IIGS RAM                                        |
| `$F0`–`$FF`   | 1 MB  | Firmware ROM overlay when `SW_BOOTROM=1`, else RAM (see §16 for slot ROM map) |

### 11.1 Video DMA bank selection via SHADOW

The video DMA source bank is selected at run-time by the `$C035` SHADOW
register (§7.5.1). The following table summarises the two operating modes:

| SHADOW state | Video DMA reads from | CPU writes to | Use case |
|:------------:|:--------------------:|:-------------:|----------|
| Enabled (bit = `0`) | `$00`/`$01` | `$00`/`$01` (normal IIe banking) | Standard Apple IIe mode — CPU writes to `$00`/`$01` and the DMA reads directly from there, no shadow copy needed |
| Disabled (bit = `1`) | `$E0`/`$E1` | `$E0`/`$E1` (CPU must use 65816 24-bit addressing) | IIGS native mode — software writes to `$E0`/`$E1` directly |

This design **does not implement a write-shadow copy engine**. There
is **no hardware that propagates writes** between `$00`/`$01` and
`$E0`/`$E1`. Instead the video DMA source is steered to follow the
CPU's natural write target:

- **Shadow enabled** → "Apple II / IIe mode": software writes to
  `$00`/`$01` expecting the data to also appear in `$E0`/`$E1` (as
  the Mega II would normally guarantee). On this FPGA we *fake* the
  shadow by pointing the video DMA at `$00`/`$01` directly;
  `$E0`/`$E1` stays whatever was last written there and software
  should not read it back expecting current screen data.
- **Shadow disabled** → "IIGS native mode": software writes directly
  to `$E0`/`$E1` using 65816 24-bit addressing; the video DMA reads
  from the same window. `$00`/`$01` is not kept in sync.

The shuffle (§6) applies as follows:

- **Legacy modes (`SW_SHR = 0`)**: both `$00`/`$01` and `$E0`/`$E1`
  are shuffled.  CPU writes and video DMA reads in either window see
  the MAIN/AUX interleaved SDRAM layout.
- **SHR mode (`SW_SHR = 1`)**: `$00`/`$01` remains shuffled (code,
  stack, IIe data); `$E0`/`$E1` is **un-shuffled** (linear SHR pixel
  layout).  The SHR video DMA path bypasses the shuffle entirely (§6.2).

The I/O page `$00C000–$00C0FF` never reaches SDRAM; every read/write
there is handled through the external I/O bus (`cs_C0XX`).

---

## 12. Reset and Power-On State

On `reset_n` low the controller asserts:

| Signal              | Value           |
|---------------------|:----------------|
| `mem_rd`, `mem_wr`  | 0               |
| `video_data_valid`  | 0               |
| cache `valid`       | 0               |
| arbiter state       | idle (video turn pending) |

All SW_* inputs are assumed deasserted by the external soft-switch module
at reset, matching Apple IIe/IIGS power-on defaults
([apple2-memory-reference.md §3](../docs_architecture/apple2-memory-reference.md)).
The first CPU instruction fetch reads through `cs_rom` with `SW_BOOTROM=1`.

---

## 13. Timing Targets

| Path                                 | Budget       |
|--------------------------------------|--------------|
| `cpu_addr → cpu_phys_addr`           | < 1 `clk` (9.93 ns), purely combinational |
| `cpu_addr → cs_rom / cs_C0XX`        | < 1 `clk`   |
| `mmu_addr_shuffle`                   | combinational, ~0.5 ns |
| Cache hit: `cpu_addr → cpu_dout`     | < 1 `clk`   |
| Cache miss total latency             | 10 `clk` (SDRAM burst) |
| Video slot to `mem_rd`               | 1 `clk` after `cpu_clk` falling edge |
| `mem_done → video_data_valid`        | 1 `clk`     |
| `dma_idle → bus_slack_cycles`        | 1 `clk` (8-bit saturating incrementer) |

All meet the 100.7 MHz target. Detailed timing analysis is documented
separately and should be added to `docs/docs_design/` when available.

---

## 14. Verification Hooks

Each sub-module exposes an optional `dbg_*` bundle (behind
```verilog
`ifdef MMU_DEBUG
``` ) carrying raw phys-addr, `aux_sel`, `cs_rom`, `hit`, `miss`,
`video_state`, `shr_tag`. The top-level module forwards these as an
optional output bus for Verilator testbench use. The release build wraps
them in ```verilog
`ifdef
``` and they do not appear in the port list fixed by the specification.

Directed tests planned:
1. Banking matrix cross-product (RAMRD × RAMWRT × 80STORE × PAGE2 × HIRES
   × ALTZP × INTCXROM × INTC3ROM × LC modes).
2. Address-shuffle sanity: randomised bank-0/1 reads compared against a
   byte-lane reference model.
3. Video-line fetch pattern: legacy HIRES 40 fetches, SHR 40 fetches\n   (pixel-only; SCB/palette handled by video generator BRAM).
4. Bus-arbiter edge cases: `mem_done` crossing `cpu_clk` edges;
   cache invalidation by soft-switch edge; CPU-write stall via
   `cpu_busy` / `mem_ready`; `bus_slack_cycles` accumulation and
   `bus_overrun` set/clear behaviour.
5. BOOTROM overlay on/off, ROMWRT on/off.
6. SHADOW-driven video DMA source: verify video fetches come from `$00`/`$01`
   when shadow enabled, from `$E0`/`$E1` when disabled, for each region bit.
7. BANK_SEL sweep: confirm `SW_BANK_SEL` `$00`–`$FE` maps bank-`$01`
   accesses to physical banks `$01`–`$FF`; verify shuffle is disabled for
   remapped banks.
8. Firmware ROM slot map: read `$C100`–`$C7FF` with `INTCXROM=0` and verify
   physical addresses land in the IOSEL blocks; verify `$C800`–`$CFFF`
   tracks `active_slot`; verify `$CFFF` clears `active_slot`.
9. Apple IIe system ROM: read `$C100`–`$CFFF` with `INTCXROM=1` and verify
   addresses resolve to bank `$FF`; read `$D000`–`$FFFF` with `LCRAM=0`
   and verify `cs_rom` asserts with bank `$FF`; verify `INTC3ROM` override
   for `$C300`–`$C3FF`.

---

## 15. Open Items / Future Work

- **(none at this time)** — the SCB/palette BRAM cache, previously listed
  here, has been incorporated into the video generator’s design scope
  (§9.5). The memory controller's SHR path is pixel-only. The bootrom,
  previously external, has been incorporated as an internal sub-module
  (§18).

---

## 16. Firmware ROM Slot Mapping — Bank `$F0`

There are no physical expansion slots in this project. All peripheral
firmware is stored on-board in bank `$F0` of the SDRAM (or bootrom
overlay when `SW_BOOTROM=1`). DEVSEL I/O decoding is handled by separate
Verilog modules and is outside the scope of this memory controller.

### 16.1 Slot ROM address scheme

Each of the seven Apple II slots (1–7) is allocated a **4 KB** region in
bank `$F0`, subdivided into two 2 KB blocks:

| Block          | Offset within 4 KB | Size   | Mapped to CPU address                      | Purpose                                         |
|----------------|:-------------------:|--------|--------------------------------------------|-------------------------------------------------|
| **IOSEL**      | `$000`–`$7FF`       | 2 KB   | `$Cs00`–`$CsFF` (only low 256 B used)     | 256-byte slot-ROM image; upper 1792 B reserved  |
| **IOSTB**      | `$800`–`$FFF`       | 2 KB   | `$C800`–`$CFFF` (expansion ROM, when selected) | 2 KB expansion ROM image for the slot       |

The first 256 bytes of the IOSEL block (`$000`–`$0FF`) are the bytes the
CPU sees at `$Cs00`–`$CsFF`. The remaining 1792 bytes (`$100`–`$7FF`)
are reserved / unused padding that keeps each slot's IOSEL block aligned
on a power-of-two boundary for simple address decoding.

### 16.2 Physical address formula

Slot *s* (1 ≤ s ≤ 7) firmware lives at:

```
IOSEL_base(s) = $F0_0000 + (s × $1000)           // $F01000, $F02000, ... $F07000
IOSTB_base(s) = $F0_0000 + (s × $1000) + $0800   // $F01800, $F02800, ... $F07800
```

Complete address map:

| Slot | IOSEL range (physical)     | IOSTB range (physical)     | CPU visible as           |
|:----:|----------------------------|----------------------------|--------------------------|
| 1    | `$F0_1000`–`$F0_17FF`     | `$F0_1800`–`$F0_1FFF`     | `$C100`–`$C1FF` / `$C800`–`$CFFF` |
| 2    | `$F0_2000`–`$F0_27FF`     | `$F0_2800`–`$F0_2FFF`     | `$C200`–`$C2FF` / `$C800`–`$CFFF` |
| 3    | `$F0_3000`–`$F0_37FF`     | `$F0_3800`–`$F0_3FFF`     | `$C300`–`$C3FF` / `$C800`–`$CFFF` |
| 4    | `$F0_4000`–`$F0_47FF`     | `$F0_4800`–`$F0_4FFF`     | `$C400`–`$C4FF` / `$C800`–`$CFFF` |
| 5    | `$F0_5000`–`$F0_57FF`     | `$F0_5800`–`$F0_5FFF`     | `$C500`–`$C5FF` / `$C800`–`$CFFF` |
| 6    | `$F0_6000`–`$F0_67FF`     | `$F0_6800`–`$F0_6FFF`     | `$C600`–`$C6FF` / `$C800`–`$CFFF` |
| 7    | `$F0_7000`–`$F0_77FF`     | `$F0_7800`–`$F0_7FFF`     | `$C700`–`$C7FF` / `$C800`–`$CFFF` |

### 16.3 CPU read path for `$C100`–`$CFFF`

When `SW_INTCXROM=0` (slot ROM active), a CPU read in the `$Cs00`–`$CsFF`
range (for slot *s*) is translated to the IOSEL block:

```
mem_addr = { 8'hF0, 1'b0, slot_num[2:0], 4'b0000, cpu_addr[7:0] }
           // slot 1 → $F0_10xx, slot 7 → $F0_70xx
           with cs_rom = 1
```

The `$C800`–`$CFFF` expansion ROM window tracks which slot was last
accessed. A register `active_slot[2:0]` latches the slot number on any
`$Cs00`–`$CsFF` access and directs subsequent `$C800`–`$CFFF` reads to
that slot's IOSTB block:

```
mem_addr = { 8'hF0, 1'b0, active_slot[2:0], 1'b1, cpu_addr[10:0] }
           // slot 1 → $F0_1800 + offset, slot 7 → $F0_7800 + offset
           with cs_rom = 1
```

An access to `$CFFF` (the CLRROM strobe) clears `active_slot` and
de-selects all expansion ROMs. Until a new slot ROM is touched,
`$C800`–`$CFFF` reads return open-bus / ROM data at `$F00000` offset.

When `SW_INTCXROM=1` (internal ROM), the entire `$C100`–`$CFFF` range
reads from the Apple IIe system ROM in bank `$FF` (see §17), bypassing
the slot map entirely.

### 16.4 `$C300` / INTC3ROM special case

When `SW_INTCXROM=0` **and** `SW_INTC3ROM=1`, slot 3 reads
(`$C300`–`$C3FF`) come from the internal ROM (the 80-column firmware)
rather than from the slot 3 IOSEL block. All other slots are unaffected.
This matches the standard IIe behaviour documented in
[apple2-memory-reference.md §3.4](../docs_architecture/apple2-memory-reference.md).

### 16.5 Region below slot 1 — `$F0_0000`–`$F0_0FFF`

The 4 KB at `$F0_0000`–`$F0_0FFF` (below slot 1) is reserved for system
firmware / boot vectors. It is not mapped to any slot's IOSEL/IOSTB.

---

## 17. Apple IIe System ROM — Bank `$FF`

The Apple IIe firmware ROM image is stored in bank `$FF` of the SDRAM /
bootrom overlay, in the region `$FF_C100`–`$FF_FFFF`. This covers the
three CPU-visible ROM areas:

| CPU address range | Size    | Physical address (bank `$FF`) | Contents                                  |
|-------------------|---------|-------------------------------|-------------------------------------------|
| `$C100`–`$CFFF`  | 3.75 KB | `$FF_C100`–`$FF_CFFF`        | Internal slot ROM (80-col fw, mouse, etc.)|
| `$D000`–`$DFFF`  | 4 KB    | `$FF_D000`–`$FF_DFFF`        | Monitor / Applesoft (upper)               |
| `$E000`–`$FFFF`  | 8 KB    | `$FF_E000`–`$FF_FFFF`        | Monitor / Applesoft (lower) + reset vector|

Total ROM image: 15.75 KB (`$C100`–`$FFFF`). The 256-byte gap at
`$FF_C000`–`$FF_C0FF` is unused (corresponds to the I/O page which is
never ROM).

### 17.1 Read routing

The system ROM is accessed via `cs_rom` in three situations, all of which
resolve to a physical read from bank `$FF`:

| Trigger                                      | CPU addr           | Physical addr              |
|----------------------------------------------|--------------------|----------------------------|
| `SW_INTCXROM=1` and CPU reads `$C100`–`$CFFF` | `$00C1xx`–`$00CFxx` | `$FF_C100` + offset      |
| `SW_INTC3ROM=1` (with `INTCXROM=0`) and CPU reads `$C300`–`$C3FF` | `$00C3xx` | `$FF_C300` + offset |
| LC read-from-ROM (`SW_LCRAM=0`) and CPU reads `$D000`–`$FFFF` | `$00Dxxx`–`$00FFxx` | `$FF_D000` + offset |

The address translation for system ROM reads:

```
mem_addr = { 8'hFF, cpu_addr[15:0] }
cs_rom   = 1
```

This is independent of `SW_ALTZP` — the system ROM image is shared;
there is no "aux ROM". `SW_ALTZP` only affects the LC *RAM* path (§7.4).

### 17.2 Interaction with BOOTROM and slot ROM

The priority for a CPU read in `$C100`–`$CFFF` is:

1. **`SW_INTCXROM=1`** → system ROM from bank `$FF` (this section).
2. **`SW_INTCXROM=0`** → slot-specific ROM from bank `$F0` (§16.3),
   except `$C300`–`$C3FF` when `SW_INTC3ROM=1` → system ROM from bank
   `$FF`.

For `$D000`–`$FFFF`:

1. **`SW_LCRAM=1`** → LC RAM in bank `$00`/`$01` (per `SW_ALTZP`, §7.4).
2. **`SW_LCRAM=0`** → system ROM from bank `$FF`.

When `SW_BOOTROM=1`, all of `$Fxxxxx` is overlaid by the bootrom
(`cs_rom=1`). Bank `$FF` is part of that overlay, so the system ROM
image is naturally included in the bootrom content. When `SW_BOOTROM=0`,
bank `$FF` is accessible as normal SDRAM (the ROM image must have been
loaded there by the bootloader before `SW_BOOTROM` was cleared).

### 17.3 Write behaviour

Writes to `$C100`–`$CFFF` and `$D000`–`$FFFF` while the ROM path is
active are discarded unless `SW_ROMWRT=1`. With `SW_ROMWRT=1` the write
is directed to SDRAM at `$FF_xxxx` (same physical address), allowing
firmware update or patching from software.

---

## 18. Bootrom Sub-Module — `bootrom`

**RTL file:** `rtl/bootrom.v` (archive baseline: [bootrom_space.v](../../rtl_archive/bootrom_space.v))
**Hex image:** [bootrom.hex](../../rtl_archive/bootrom.hex)

The bootrom is now instantiated **inside** `apple2_memory` rather than
being a separate top-level module. This eliminates the external `cs_rom` /
`rom_rdata` port handshake and reduces the top-level port count.

### 18.1 Module interface

```verilog
module bootrom (
    input             clock,
    input  [7:0]      address,
    input             rden,
    output reg [7:0]  q
);
```

| Port       | Width | Direction | Description                                |
|------------|:-----:|:---------:|--------------------------------------------|
| `clock`    | 1     | in        | System clock (`clk`), same as all other sub-modules |
| `address`  | 12    | in        | Byte address into the 256 B ROM image       |
| `rden`     | 1     | in        | Read enable — qualifies `address`          |
| `q`        | 8     | out       | Read data, registered (1-cycle latency)    |

### 18.2 Implementation

The module is a simple synchronous-read BRAM holding 256 × 8-bit bytes,
initialised at elaboration time from `bootrom.hex` via `$readmemh`. The
synthesis tool infers a single BRAM18 (or equivalent) with no write port.

```verilog
reg [7:0] rom_buffer[0:256];

initial begin
    $readmemh("bootrom.hex", rom_buffer);
end

always @(posedge clock) begin
    if (rden)
        q <= rom_buffer[address];
end
```

### 18.3 Integration with `apple2_memory`

The top-level wrapper drives the bootrom instance as follows:

```
bootrom_address = cpu_addr[7:0]
bootrom_rden    = cs_rom & cpu_rw       // read-enable only on ROM-targeted reads
rom_rdata       = bootrom_q             // feeds the cpu_dout mux (§7.8)
```

`cs_rom` is generated by `mmu_cpu_xlate` (§7) and is now purely internal
— it no longer appears on `apple2_memory`'s top-level port list. The
`rom_rdata` input port is also removed; `cpu_dout` sources its ROM byte
directly from `bootrom.q`.

### 18.4 Address mapping

The 8-bit `address` input covers a 256 B window. When `cs_rom` is active,
`mmu_cpu_xlate` presents the lower 8 bits of the translated ROM address
on `cpu_addr[7:0]`. The bootrom image therefore contains the boot
vectors and initial firmware needed before the system ROM in bank `$FF`
is loaded into SDRAM by the bootloader.

**Overlay aliasing:** The `SW_BOOTROM=1` overlay intercepts the entire
1 MB range `$F0_0000`–`$FF_FFFF` (§7.6), but the BRAM is only 256 B
addressed by `cpu_addr[7:0]`. Addresses above 256 B alias — i.e. the
same 256 B image is mirrored every `$100` bytes across the overlay
window. The bootloader firmware is responsible for loading the full
system ROM image (bank `$FF`, slot ROMs in bank `$F0`) into SDRAM
before clearing `SW_BOOTROM`. Only the reset vector and minimal boot
code need to reside in the 256 B BRAM; all other ROM content is served
from SDRAM once the overlay is disabled.

### 18.5 Timing

The registered read (`always @(posedge clock)`) adds exactly **one `clk`
cycle** of latency. Because ROM reads only occur on cache misses where
the CPU slot already tolerates multi-cycle latency, this pipeline stage
does not affect the critical path or the bus-arbiter timing budget (§13).
