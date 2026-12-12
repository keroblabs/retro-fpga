# SPI Flash Master RTL Design Document

**Date**: 10 June 2026
**Module**: `spi_flash_master` — [rtl/spi_flash_master/spi_flash_master.v](../../rtl/spi_flash_master/spi_flash_master.v)
**Status**: Design — initial release
**Related**:
- [apple2_top_design.md](apple2_top_design.md)
- [onboard_io_design_2026-03-23.md](onboard_io_design_2026-03-23.md)
- [../docs_prompts/spi-master-proposal.md](../docs_prompts/spi-master-proposal.md) (original requirements)

**Revision history**:
- 10 June 2026 — Initial release. Architecture, register map, command
  workflow, FSM, and firmware-usage guide derived from
  `docs/docs_prompts/spi-master-proposal.md` plus the clarifications
  captured in §15.

---

## 1. Purpose

The `spi_flash_master` block is a synthesizable SPI-master controller
intended to drive **up to four standard NOR SPI flash chips** from the
Apple II/IIGS CPU bus. It exposes a small register window in the
`$C0F0`–`$C0F6` slice of the `$C0xx` I/O page and offloads byte-level
shifting, address marshalling, and chip-select sequencing into a state
machine clocked from the system clock.

The block contains its own data buffers — a **4 KiB temporary SRAM**
(used for page-program source data and read destination data) and a
**16-byte command/data SRAM** (used for command + address + size +
status). Both buffers are local BRAMs so the IP is self-contained.
Software stages a transfer by filling the buffers, then writes the
control register to launch the FSM; the FSM raises a busy bit while the
SPI bus is in use and returns to idle when the transfer is complete.

The block targets Verilator simulation today and is written for vendor
portability (inferred BRAM, no vendor primitives, no clock primitives).

---

## 2. Module Interface

### 2.1 Inputs

| Signal          | Width | Description                                       |
|-----------------|-------|---------------------------------------------------|
| `clk`           | 1     | System clock (100.7 MHz)                          |
| `reset_n`       | 1     | Active-low asynchronous reset                     |
| `cpu_addr`      | 8     | CPU address bus, low 8 bits (`$C0xx`)             |
| `cpu_din`       | 8     | CPU write data                                    |
| `cpu_rw`        | 1     | 1 = read, 0 = write                               |
| `cpu_phi`       | 1     | One-clk CPU bus-cycle pulse (matches `cpu_phi_pulse` in `apple2_top.v`) |
| `cs_spi_flash`  | 1     | $C0xx qualifier (asserted by the MMU)             |
| `m_spi_miso`    | 1     | SPI Master-In Slave-Out (from the flash MISO pad) |

### 2.2 Outputs

| Signal           | Width | Description                                        |
|------------------|-------|----------------------------------------------------|
| `cpu_dout`       | 8     | Read data to CPU                                   |
| `spi_flash_bus_cs` | 1   | This block owns the CPU read bus this cycle       |
| `m_spi_mosi`     | 1     | SPI Master-Out Slave-In                            |
| `m_spi_sclk`     | 1     | SPI clock (idles low — Mode 0)                     |
| `m_spi_cs0`      | 1     | SPI chip-select for flash device 0 (active low)    |
| `m_spi_cs1`      | 1     | SPI chip-select for flash device 1 (active low)    |
| `m_spi_cs2`      | 1     | SPI chip-select for flash device 2 (active low)    |
| `m_spi_cs3`      | 1     | SPI chip-select for flash device 3 (active low)    |

> All four `m_spi_csN` lines are driven; only the selected device's
> line goes low during a transfer (see §5.3). Unused lines stay high.

---

## 3. Architecture

### 3.1 Block Diagram

```
                     ┌───────────────────────────────────────────────────────┐
                     │                  spi_flash_master                     │
   cpu_addr[7:0] ───►│ ┌──────────────┐    ┌──────────────────────┐          │
   cpu_din[7:0]  ───►│ │ Address      │    │ Register File &      │          │──► cpu_dout[7:0]
   cpu_rw        ───►│ │ Decode       │───►│ CPU Read MUX         │          │──► spi_flash_bus_cs
   cpu_phi       ───►│ │ ($C0F0..F6)  │    │ (ctrl/status/addr)   │          │
   cs_spi_flash  ───►│ └──────────────┘    └─────────┬────────────┘          │
                     │                               │ go_pulse              │
                     │                               ▼                       │
                     │                     ┌──────────────────────┐          │──► m_spi_sclk
                     │                     │  SPI Engine FSM      │──────────│──► m_spi_mosi
                     │                     │  + SCLK divider      │◄─────────│◄── m_spi_miso
                     │                     │  + bit/byte counters │          │──► m_spi_cs0..3
                     │                     └──────┬───────────────┘          │
                     │            engine R/W port │                          │
                     │              ┌─────────────┴────────────┐             │
                     │              ▼                          ▼             │
                     │  ┌───────────────────────┐   ┌──────────────────────┐ │
                     │  │  cmd/data SRAM        │   │  temp SRAM           │ │
                     │  │  (16 × 8, 4-bit addr) │   │  (4096 × 8, 12-bit)  │ │
                     │  │  (bootrom-style R/W)  │   │  (bootrom-style R/W) │ │
                     │  └─────────▲─────────────┘   └─────────▲────────────┘ │
                     │            │ CPU R/W port              │ CPU R/W port │
                     │            │  (when !busy)             │  (when !busy)│
                     │            └────────┬──────────────────┘              │
                     │                     │ access mux                      │
                     │                     │ (engine when busy,              │
                     │                     │  CPU when idle)                 │
                     └─────────────────────┴─────────────────────────────────┘
```

### 3.2 Functional Blocks

1. **Address Decode** — Combinational decode of `cpu_addr[7:0]` into the
   seven register selects (`addr_data1`, `addr_data2`, `addr_taddr`,
   `addr_clkdiv`, `addr_caddr`, `addr_ctrl`, `addr_status`). See §4.
2. **Register File** — Holds the 12-bit temporary-SRAM pointer
   `taddr[11:0]`, the 4-bit command/data SRAM pointer `caddr[3:0]`, the
   2-bit chip-select index `cs_idx[1:0]`, the 8-bit clock divider
   `clkdiv[7:0]`, and the 1-bit `busy` status. The CPU read MUX
   re-projects these into `$C0F2`/`$C0F4`/`$C0F5`/`$C0F3`/`$C0F6` reads.
3. **SRAM Access Arbiter** — A static mux. When `busy=0`, the CPU side
   drives the SRAM address/data/wren/rden lines (via the auto-increment
   logic in §6.4). When `busy=1`, the engine side drives them. CPU
   writes to `$C0F0`/`$C0F1` while `busy=1` are silently dropped; reads
   return the last latched BRAM `q`. See §6 and §15 (q6).
4. **SPI Engine FSM** — Sequences the SPI transfer: pulls `cs_idx`-line
   low, drives `m_spi_mosi` and `m_spi_sclk` from a 8-bit divider,
   shifts TX bytes out of the cmd/data or temp SRAM, shifts RX bytes
   into the temp SRAM (read command) or cmd/data SRAM byte 1 (read-
   status command), then deasserts CS and returns to idle. See §7.
5. **Internal SRAMs** — Two synthesizable BRAM modules
   (`spi_flash_sram_16` and `spi_flash_sram_4k`) sharing the
   bootrom-style read/write port the proposal requires. See §6.

---

## 4. CPU Register Map ($C0F0–$C0F6)

| Address | Name      | R/W | Description                                                                                                                                       |
|---------|-----------|-----|---------------------------------------------------------------------------------------------------------------------------------------------------|
| `$C0F0` | DATA1     | R/W | Temporary SRAM byte port. Read returns `temp_sram[taddr]`; write stores `cpu_din` into `temp_sram[taddr]`. **Auto-increment `taddr` after the access** (post-increment, wraps mod 4096). |
| `$C0F1` | DATA2     | R/W | Command/data SRAM byte port. Read returns `cmd_sram[caddr]`; write stores `cpu_din` into `cmd_sram[caddr]`. **Auto-increment `caddr` after the access** (post-increment, wraps mod 16). |
| `$C0F2` | TADDR     | R/W | Temporary SRAM pointer. **Write**: `taddr[11:4] ← cpu_din[7:0]`, `taddr[3:0] ← 4'h0`. **Read**: returns `taddr[11:4]`.                            |
| `$C0F3` | CLKDIV    | R/W | SPI clock divider. SCLK period = `2*(CLKDIV+1)` system-clock periods (see §5.2). **Reset value**: `0x03` (~12.5 MHz @ 100.7 MHz clk).             |
| `$C0F4` | CADDR     | R/W | Command/data SRAM pointer. **Write**: `caddr[3:0] ← cpu_din[3:0]`, bits `[7:4]` discarded. **Read**: returns `{4'h0, caddr[3:0]}`.                |
| `$C0F5` | CTRL      | R/W | **Write**: `cs_idx[1:0] ← cpu_din[1:0]`, then trigger the FSM to execute the command in `cmd_sram[0]`. Bits `[7:2]` reserved (read 0, write ignored). **Read**: returns `{6'h00, cs_idx}`. Writes are ignored while `busy=1`. |
| `$C0F6` | STATUS    | R   | **Read**: bit 7 = `busy` (1 = transfer pending, 0 = idle). Bits `[6:0]` reserved (read 0). **Writes ignored.**                                    |
| `$C0F7` | —         | —   | Unmapped. Reads return 0; writes ignored; `spi_flash_bus_cs=0`.                                                                                  |

> **CPU read latency.** All seven CPU reads above are *combinational*
> through the bus-cs MUX. The BRAM read data driving `$C0F0` and
> `$C0F1` is the registered `q` of each SRAM (single-clk latency from
> the most recent address change). Auto-increment is sequenced such
> that `q` has settled by the next CPU bus cycle (§6.4).
>
> **Auto-increment direction.** Always +1, post-access, on both reads
> and writes of `$C0F0`/`$C0F1`. Wraps to 0 at the buffer boundary
> (4096 for `taddr`, 16 for `caddr`).

### 4.1 cmd/data SRAM byte usage

The block treats the cmd/data SRAM as raw 16 bytes. By convention the
firmware lays out a pending transfer at the bottom of the buffer:

| Byte   | Field        | Used by command(s)                  |
|--------|-------------|--------------------------------------|
| 0      | CMD opcode   | All commands (0x02, 0x03, 0x04, 0x05, 0x06, 0x20, 0x60) |
| 1      | ADDR[23:16]  | 0x02, 0x03, 0x20 — and the **read** byte for 0x05 (status) |
| 2      | ADDR[15:8]   | 0x02, 0x03, 0x20                     |
| 3      | ADDR[7:0]    | 0x02, 0x03, 0x20                     |
| 4      | SIZE[15:8]   | 0x03                                 |
| 5      | SIZE[7:0]    | 0x03                                 |
| 6–15   | Free         | Firmware scratch — never touched by the engine |

Notes:
- For commands that have no address (0x04, 0x06, 0x60) the engine reads
  only `cmd_sram[0]`.
- For 0x05 (read status) the engine writes the returned byte to
  `cmd_sram[1]` (overwriting whatever was there).
- Bytes 6–15 are guaranteed never read or written by the engine and
  may be used as firmware scratch.

---

## 5. SPI Bus Protocol

### 5.1 Mode

The block implements **SPI Mode 0 only**, matching standard NOR flash:

| Parameter | Value                                                                |
|-----------|----------------------------------------------------------------------|
| CPOL      | 0 — SCLK idles low                                                   |
| CPHA      | 0 — MOSI shifted on SCLK falling edge; MISO sampled on SCLK rising edge |
| Bit order | MSB first                                                            |
| CS active | Active low (one of `m_spi_cs0..3`; the other three remain high)      |

### 5.2 SCLK generation

A free-running 8-bit counter (`sclk_cnt`) clocked from `clk` divides the
system clock down to the requested half-period:

```
On each clk:
    if  (sclk_cnt == CLKDIV) sclk_cnt <= 0; sclk_tick <= 1;
    else                     sclk_cnt <= sclk_cnt + 1; sclk_tick <= 0;

m_spi_sclk toggles on every sclk_tick that the engine is in a SHIFT-
phase state (otherwise it is held low).
```

Therefore `SCLK_period = 2 * (CLKDIV + 1) * clk_period`. At
`clk = 100.7 MHz`:

| `$C0F3` | SCLK frequency |
|---------|---------------|
| 0       | ~50.4 MHz     |
| 1       | ~25.2 MHz     |
| 2       | ~16.8 MHz     |
| 3 (reset) | ~12.6 MHz   |
| 7       | ~6.3 MHz      |
| 255     | ~196 kHz      |

> The reset value (`0x03`) gives ~12.6 MHz, comfortably within the
> tolerance of every common 3.3 V NOR flash. Firmware can lower
> `CLKDIV` after detecting the flash device.

### 5.3 Chip-select sequencing

For every command the engine drives:

```
CS active   |  ▁▁▁▁▁▁▁▁▁▁▁▁▁▁▁  (cs_idx-th line goes low)
             ▶ tCSS ◀
SCLK        |        ___...___  (toggling for the duration of the byte phase)
             ▶ tCSH ◀
CS inactive | ▁▁▁▁▁▁         ▔▔▔▔▔▔▔▔▔▔  (back high)
```

`tCSS` and `tCSH` are each one SCLK half-period (`CLKDIV + 1` system
clocks) — enough to satisfy any common flash device when `CLKDIV ≥ 1`.

### 5.4 Bit-level shift

For each TX byte:
1. The byte is loaded into an 8-bit shift register on entry to the byte
   phase. `m_spi_mosi ← tx_shift[7]` is presented before the first
   SCLK rising edge so the slave can sample it.
2. On every SCLK falling edge: `tx_shift <= {tx_shift[6:0], 1'b0}`.
   `m_spi_mosi` therefore follows `tx_shift[7]`.
3. After 8 SCLK cycles the byte is done.

For each RX byte:
1. `rx_shift` starts at 0.
2. On every SCLK rising edge: `rx_shift <= {rx_shift[6:0], m_spi_miso_sync}`.
3. After 8 SCLK cycles, the captured byte is written to the destination
   SRAM (see §7).
4. Outgoing `m_spi_mosi` is 0 during pure RX phases.

`m_spi_miso` is double-flop synchronized into the `clk` domain before
use (`m_spi_miso_sync`); this is consistent with how `io_spi_slave`
handles its asynchronous SPI inputs.

---

## 6. Internal SRAMs and access multiplexing

### 6.1 `spi_flash_sram_16` (command/data SRAM)

| Port        | Width | Direction | Description                         |
|-------------|-------|-----------|-------------------------------------|
| `clock`     | 1     | in        | System clock                        |
| `address`   | 4     | in        | Byte address (0..15)                |
| `wren`      | 1     | in        | Write enable                        |
| `rden`      | 1     | in        | Read enable                         |
| `d`         | 8     | in        | Write data                          |
| `q`         | 8     | out (reg) | Read data, valid one clk after `rden` |

### 6.2 `spi_flash_sram_4k` (temporary SRAM)

Identical interface to §6.1 but `address` is 12 bits wide (0..4095).

Both modules are direct adaptations of `bootrom.v`'s single-port BRAM
pattern. The body is:

```verilog
reg [7:0] mem [0:DEPTH-1];
always @(posedge clock) begin
    if (wren) mem[address] <= d;
    if (rden) q             <= mem[address];
end
```

Vendor toolchains infer a single-port BRAM (write-first conflict
resolution where supported); Verilator simulates the literal NBA order.
**The parent design never asserts `wren=1` and `rden=1` in the same
cycle**, so the conflict mode is academic (see §7.7).

### 6.3 Access multiplexing

A single mux per SRAM selects between the CPU access path and the
engine access path:

```
if (busy)  drive the SRAM ports from the engine
else       drive the SRAM ports from the CPU auto-increment logic
```

The mux is purely combinational on `busy` so there is no transition
hazard: while `busy=1`, the engine drives every SRAM cycle; while
`busy=0`, the CPU drives every SRAM cycle. The `busy` bit only
transitions outside of a CPU bus event because the FSM is launched on
the same cpu_phi that sets `busy=1` (write to `$C0F5`), and clears
`busy` autonomously when the FSM hits IDLE.

### 6.4 CPU side: auto-increment sequencing

The CPU read of `$C0F0`/`$C0F1` returns the registered `q` of the
respective SRAM. To make this work without explicit "prefetch the next
byte" handshake from software the access sequencer guarantees that
`q` always reflects `mem[<current pointer>]` whenever `busy=0`:

```
On each clk (when busy=0):
    Default outputs to the SRAM:
        address = <current pointer>   (taddr or caddr)
        rden    = 1                   (continuous read of the current byte)
        wren    = 0

    On cpu_phi:
        if (CPU writes $C0Fx pointer register):
            <pointer> <= (decoded new value)        // see §4
            // Next clk: SRAM is now reading at the new address; q
            // will reflect the new byte two clocks after the write.
        if (CPU writes $C0F0 / $C0F1):
            wren    <= 1
            rden    <= 0
            d       <= cpu_din
            address <= <current pointer>
            // After the write: increment the pointer.
            <pointer> <= <pointer> + 1
        if (CPU reads $C0F0 / $C0F1):
            // q is already the right byte; cpu_dout MUX returns it.
            // Increment the pointer for the next access:
            <pointer> <= <pointer> + 1
```

> **Settling time.** A CPU bus cycle is ~100 clk wide at typical Apple II
> speed. A pointer update therefore has ~99 clk of margin before the
> next CPU access, far more than the 1-clk BRAM read latency. The
> design is correct even at the 14 MHz fast-mode CPU rate (~7 clk per
> bus cycle).
>
> **CPU writes do not lose data on streaming.** A write that asserts
> `wren=1` for one clk is followed by `rden=1` on the next clk at the
> incremented address; the BRAM `q` after that clk is the new
> address's contents (never the just-written byte at the previous
> address). The CPU never observes a stale write hazard.

---

## 7. SPI Engine FSM

The engine carries three coordinated counters and a small set of
snapshot registers:

| Name           | Width | Purpose                                                       |
|----------------|-------|---------------------------------------------------------------|
| `bit_cnt`      | 4     | Counts SCLK rising edges within a byte (0..8, wraps at byte boundary) |
| `byte_cnt`     | 16    | Counts bytes within the current phase (covers 1..65535 for `0x03`) |
| `sclk_cnt`     | 8     | SCLK divider counter (0..CLKDIV)                              |
| `opcode`       | 8     | Snapshot of `cmd_sram[0]`, captured at the end of `S_FETCH` for byte 0 |
| `temp_base`    | 4     | Snapshot of `cmd_sram[2][3:0]` (= flash ADDR bits [11:8])     |
| `rx_size_hi`   | 8     | Snapshot of `cmd_sram[4]` (high byte of read length for `0x03`). The low byte (`cmd_sram[5]`) is consumed directly from `cmd_sram_q` in `S_SIZE_LO_LAT` and concatenated on the fly to form the full 16-bit count. |
| `temp_eng_addr`| 12    | Engine-side temp SRAM pointer (program source / read destination) |
| `cs_idx_lat`   | 2     | Latched chip-select index (latched on `go_pulse`)             |
| `tx_shift`     | 8     | TX shift register (MSB first)                                 |
| `rx_shift`     | 8     | RX shift register (MSB first)                                 |
| `sclk_q`       | 1     | Registered SCLK output                                        |

A *phase* is one of: **CMD** (1 byte from `cmd_sram[0]`), **ADDR**
(3 bytes from `cmd_sram[1..3]`), **SIZE_FETCH** (internal, 2-byte SRAM
read; no SCLK), **TX_DATA** (256 bytes from `temp_sram`), **RX_DATA**
(N bytes into `temp_sram` or `cmd_sram[1]`). Each phase ends when
`byte_cnt` reaches its target for that phase.

### 7.1 Top-level state diagram

```
        ┌──────┐  ctrl write (go_pulse)
        │ IDLE │──────────────┐
        └──────┘              │
            ▲                 ▼
            │           ┌───────────────┐
            │           │  S_CS_SETUP   │  (assert cs_idx-th line low,
            │           │  wait CLKDIV+1│  hold one SCLK half-period)
            │           │  clk cycles   │
            │           └─────┬─────────┘
            │                 │
            │                 ▼
            │           ┌──────────────┐   ┌──────────────┐
            │   ┌──────►│   S_FETCH    │──►│   S_SHIFT    │
            │   │       │  rden=1 on   │   │  toggle SCLK │
            │   │       │  source      │   │  shift bits  │
            │   │       │  (1 clk; q   │   │  sample MISO │
            │   │       │  latched on  │   │  drive MOSI  │
            │   │       │  next clk)   │   └──────┬───────┘
            │   │       └──────────────┘          │ bit_cnt == 8
            │   │                                 ▼
            │   │                          ┌──────────────┐
            │   │                          │  S_COMMIT    │ (RX bytes:
            │   │                          │  wren=1 to   │  write
            │   │                          │  dest SRAM)  │  rx_shift)
            │   │                          └──────┬───────┘
            │   │                                 │
            │   │                                 ▼
            │   │                          ┌──────────────┐
            │   └──────────────────────────│  S_NEXT      │
            │                              │  advance     │
            │                              │  byte_cnt /  │
            │                              │  phase       │
            │                              └──────┬───────┘
            │                                     │
            │                            phase complete?
            │                                     │ yes
            │                                     ▼
            │                              ┌──────────────┐
            │                              │  S_CS_HOLD   │ (hold CS low
            │                              │  CLKDIV+1 clk│  one half SCLK)
            │                              └──────┬───────┘
            │                                     ▼
            │                              ┌──────────────┐
            │                              │ S_CS_DEASRT  │ (CS line back
            │                              │  CLKDIV+1 clk│  high)
            │                              └──────┬───────┘
            │                                     │
            └─────────────────────────────────────┘  busy <= 0
```

Notes:
- `S_FETCH` and `S_SHIFT` repeat once per byte of the current phase.
- `S_COMMIT` is entered only for RX phases (`0x03`, `0x05`); for TX
  phases the FSM goes directly from `S_SHIFT` to `S_NEXT` when
  `bit_cnt == 8`.
- `S_NEXT` may stay in the same phase (next byte → `S_FETCH`), move to
  the next phase (e.g. `CMD → ADDR → SIZE_FETCH → RX_DATA` for `0x03`),
  or move to `S_CS_HOLD` if the dispatch table indicates the command
  is complete.
- `SIZE_FETCH` is an internal sub-state visited only for `0x03`: it
  reads `cmd_sram[4]` and `cmd_sram[5]` to load `rx_size`, then
  transitions to `RX_DATA`. Two clocks total, no SCLK activity.

### 7.2 Command dispatch table

| Opcode | Name              | Phase sequence                  | RX destination                                                 |
|--------|------------------|--------------------------------|-----------------------------------------------------------------|
| 0x02   | Page program     | CMD → ADDR → TX_DATA(256)      | —                                                               |
| 0x03   | Read data        | CMD → ADDR → SIZE_FETCH → RX_DATA(rx_size) | `temp_sram[(start + byte_cnt) mod 4096]`           |
| 0x04   | Write disable    | CMD                            | —                                                               |
| 0x05   | Read status      | CMD → RX_DATA(1)               | `cmd_sram[1]`                                                   |
| 0x06   | Write enable     | CMD                            | —                                                               |
| 0x20   | Sector erase     | CMD → ADDR                     | —                                                               |
| 0x60   | Chip erase       | CMD                            | —                                                               |
| other  | (illegal)        | CMD only                       | CS still asserts and releases so the bus is left in a clean state. |

The opcode is **latched into `opcode` at the end of the CMD-phase fetch**
(when `cmd_sram[0]` becomes available in `q`); this lets `S_NEXT` use a
simple combinational lookup against `opcode` to decide the next phase
without re-reading `cmd_sram[0]`. `cmd_sram[0]` cannot change during
the transfer because the CPU access mux is locked while `busy=1`, so
the latched value matches the SRAM contents.

### 7.3 TX data source for `0x02` (program page)

`temp_sram` starting address for the 256-byte burst comes from the
flash address itself: `temp_start[11:8] = cmd_sram[2][3:0]` — i.e.
bits **[11:8] of the 24-bit flash address**, which fall in the low
nibble of `ADDR_MID` (which the firmware stages in `cmd_sram[2]`,
per §4.1). Bits `[7:0]` of the burst pointer increment from 0 to 255.

Equivalently:

```
temp_burst_addr = { cmd_sram[2][3:0], byte_cnt[7:0] }
```

This matches §3.1 of the proposal: *"The [11:8] bits will be used to
set the starting point from the 4K internal SRAM."* The bit indices
are those of the 24-bit flash address; the corresponding source byte
in `cmd_sram` is byte 2 (`ADDR_MID`).

### 7.4 RX destination for `0x03` (read data)

`temp_sram` starting address for the N-byte capture is derived the
same way, but using bits `[11:9]` of the flash address — a 512-byte
aligned start. The byte counter increments and the address wraps mod
4096 if the read overruns the buffer (per §3.2 of the proposal):

```
temp_capture_addr[11:0] = (start[11:0] + byte_cnt[11:0]) mod 4096

where start[11:0] = { cmd_sram[2][3:1], 9'b0 }
```

The FSM counts up to the full 16-bit `N` and stops; whether the data
overwrites earlier bytes is the firmware's responsibility (per the
proposal).

### 7.5 RX destination for `0x05` (read status)

The single received byte is written to `cmd_sram[1]`. This **overwrites
ADDR[23:16]** (since the status command does not transmit an address)
— matching §2.1.3 of the proposal.

### 7.6 Per-byte sub-FSM

Within each byte the engine runs the following micro-sequence. The
sub-FSM is implemented as three top-level states (`S_FETCH`, `S_SHIFT`,
`S_COMMIT`) — see §7.1 — coordinated by the SCLK divider's
`sclk_tick` pulse.

#### 7.6.1 Source/destination per phase

Just before entering `S_FETCH` (TX bytes) or just after `S_SHIFT`'s
last rising edge (RX bytes), the engine selects the SRAM and the
address:

| Phase           | TX source                                      | RX destination                              |
|-----------------|------------------------------------------------|---------------------------------------------|
| CMD             | `cmd_sram[0]`                                  | —                                           |
| ADDR            | `cmd_sram[1 + byte_cnt[1:0]]`                  | —                                           |
| SIZE_FETCH      | (internal — no SCLK; reads `cmd_sram[4]`, then `cmd_sram[5]` and concatenates into `rx_size`) | —                                           |
| TX_DATA (0x02)  | `temp_sram[{temp_base, byte_cnt[7:0]}]`        | —                                           |
| RX_DATA (0x03)  | `temp_sram` read with `d = 0`                  | `temp_sram[temp_eng_addr]`; `temp_eng_addr++` (mod 4096) after each commit |
| RX_DATA (0x05)  | (no source; MOSI driven 0)                     | `cmd_sram[1]`                               |

Snapshot register loads:
- `opcode    ← cmd_sram_q` at the end of `S_FETCH` for the CMD phase.
- `temp_base ← cmd_sram_q[3:0]` at the end of `S_FETCH` for ADDR byte 1
  (i.e. when reading `cmd_sram[2]`).
- `temp_eng_addr ← {temp_base[3:1], 9'b0}` at the start of `RX_DATA`
  for `0x03`. (For `0x02`, `temp_eng_addr` is not used — `S_FETCH`
  computes the source address directly as `{temp_base, byte_cnt[7:0]}`.)
- `rx_size`'s high/low halves load from `cmd_sram_q` during the
  two `SIZE_FETCH` clocks.

#### 7.6.2 S_FETCH (one or two clocks)

```
clk N:    rden=1, address=<source>     ; q becomes valid on clk N+1
clk N+1:  capture q into tx_shift (for TX byte) or into a snapshot reg
          (for CMD opcode / temp_base / rx_size halves)
          transition to S_SHIFT (TX/RX bytes) or stay in S_FETCH
          for the next snapshot byte (CMD/ADDR/SIZE_FETCH multi-byte)
```

For RX-only phases (`0x05`'s data byte, `0x03`'s data bytes) the
"fetch" step is just `tx_shift ← 8'h00` — no SRAM read.

#### 7.6.3 S_SHIFT (8 SCLK cycles per byte)

```
on entry:
    bit_cnt <= 0
    sclk_q  <= 0       (was held low through S_FETCH)
    MOSI    <= tx_shift[7]       (combinational output)

on each sclk_tick:
    if sclk_q == 0:                                   ; about to rise
        sclk_q  <= 1
        rx_shift <= { rx_shift[6:0], m_spi_miso_sync } ; sample MISO
        bit_cnt  <= bit_cnt + 1                        ; 0→1, 1→2, ..., 7→8
    else:                                              ; about to fall
        sclk_q  <= 0
        if bit_cnt == 8:                               ; finished 8 rising edges
            transition to S_COMMIT (RX) or S_NEXT (TX)
        else:
            tx_shift <= { tx_shift[6:0], 1'b0 }        ; shift MOSI to next bit
```

> **Bit-counter width.** `bit_cnt` is 4 bits wide because the
> comparison `bit_cnt == 8` happens on the falling edge *after* the
> increment to 8. With a 3-bit counter the increment from 7 would wrap
> to 0 and the comparison would never fire.

#### 7.6.4 S_COMMIT (RX bytes only, one clock)

```
clk M:    wren=1, address=<dest>, d=rx_shift          ; commit RX byte
clk M+1:  transition to S_NEXT
```

For RX_DATA in command `0x03`, `temp_eng_addr` increments to the next
12-bit address (wraps mod 4096) at the same clk as the wren pulse.

#### 7.6.5 S_NEXT (one clock)

```
if (byte_cnt + 1 < phase_byte_max):
    byte_cnt <= byte_cnt + 1
    goto S_FETCH (next byte of same phase)
else:
    byte_cnt <= 0
    goto next phase per §7.2 dispatch table
    (or S_CS_HOLD if the command is complete)
```

#### 7.6.6 Continuous-output combinational signals

```
m_spi_mosi  = (state == S_SHIFT) ? tx_shift[7] : 1'b0
m_spi_sclk  = (state == S_SHIFT) ? sclk_q      : 1'b0
m_spi_cs0..3 = inverted one-hot(cs_idx_lat) AND (state != S_IDLE)
              AND (state != S_CS_DEASSERT_LAST_CLK)
```

(`cs_idx_lat` is sampled into a 2-bit register when `go_pulse` fires
and held for the entire transfer. CS lines are deasserted on the very
last clock of `S_CS_DEASSERT` and on every `S_IDLE` clock.)

### 7.7 SRAM access sequencing inside the FSM

The engine drives each SRAM with at most one of `rden` / `wren` per
cycle (the "never both" rule from §6.2):

1. **TX byte fetch** (CMD / ADDR / TX_DATA / SIZE_FETCH): `S_FETCH`
   asserts `rden=1, wren=0` on the relevant SRAM for one clock. On the
   next clock, `q` is valid and is captured into `tx_shift` (for TX
   bytes) or the appropriate snapshot register (`opcode`,
   `temp_base`, `rx_size[15:8]`, `rx_size[7:0]`).
2. **RX byte commit** (RX_DATA): `S_COMMIT` asserts `wren=1, rden=0,
   d=rx_shift, address=<dest>` for one clock. The byte is durably
   stored before `S_NEXT`.
3. **Idle gap**: while `S_SHIFT` is shifting, `wren=0` and `rden=0`
   on both SRAMs. The previously-fetched `tx_shift` is shifted out
   independently of SRAM state, so the SRAM is free for the next
   `S_FETCH` to begin as soon as `S_SHIFT` completes.

No cycle ever has both `wren=1` and `rden=1` on the same SRAM, and no
two transactions (CPU + engine) target the same SRAM simultaneously
because the §6.3 access mux selects exactly one master per cycle.

### 7.8 Reset behavior

On `reset_n=0`:
- FSM state → `S_IDLE`.
- `taddr`, `caddr`, `cs_idx`, `cs_idx_lat`, `byte_cnt`, `bit_cnt`,
  `tx_shift`, `rx_shift`, `sclk_cnt`, `sclk_q`, `busy`, `opcode`,
  `temp_base`, `rx_size`, `temp_eng_addr` → all zero.
- `clkdiv` ← `8'h03` (gives the ~12.6 MHz SCLK default).
- All four `m_spi_csN` ← 1 (deasserted).
- `m_spi_mosi` ← 0, `m_spi_sclk` ← 0.
- The SRAM contents are **not** cleared on reset (typical BRAM
  behavior); firmware must explicitly fill the cmd/data SRAM before
  launching the first transfer.

---

## 8. Command Workflows (firmware-side cookbook)

> All workflows assume `busy=0` at the start; firmware must always
> poll `$C0F6` bit 7 before staging a new transfer.

### 8.1 Page program (0x02)

```
1. Wait until [$C0F6].7 == 0.
2. Stage source data:
     ; The hardware will fetch the 256 source bytes from
     ;   temp_sram[ (addr_mid & $0F) * 256 .. + 255 ]
     ; so place the page-aligned source buffer at that location:
     LDA addr_mid
     AND #$0F
     ASL              ; (addr_mid & $0F) << 4 → taddr[11:4] byte
     ASL
     ASL
     ASL
     STA $C0F2        ; taddr = (addr_mid & $0F) << 8, page-aligned
     LDX #0
loop:
     LDA src,X
     STA $C0F0        ; auto-increment
     INX
     CPX #$00
     BNE loop         ; 256 bytes
3. Stage command:
     LDA #$00
     STA $C0F4        ; caddr = 0
     LDA #$02         ; opcode
     STA $C0F1        ; cmd_sram[0]
     LDA addr_hi      ; ADDR[23:16]
     STA $C0F1        ; cmd_sram[1]
     LDA addr_mid     ; ADDR[15:8] — low nibble selects the source page
     STA $C0F1        ; cmd_sram[2]
     LDA addr_lo      ; ADDR[7:0]
     STA $C0F1        ; cmd_sram[3]  (auto-increment moved caddr to 4)
4. Launch:
     LDA #cs_idx       ; chip-select index 0..3
     STA $C0F5
5. Poll:
     poll: LDA $C0F6
           BMI poll    ; bit 7 set ⇒ still busy
6. Optional: issue 0x05 to read status register, then 0x04 to disable
   writes (NOR flash standard sequence).
```

### 8.2 Read data (0x03)

```
1. Wait until [$C0F6].7 == 0.
2. Stage command:
     LDA #$00
     STA $C0F4
     LDA #$03         ; opcode
     STA $C0F1
     LDA addr_hi      ; ADDR[23:16]
     STA $C0F1        ; cmd_sram[1]
     LDA addr_mid     ; ADDR[15:8] — bits [3:1] select the dest 512-byte region
     STA $C0F1        ; cmd_sram[2]
     LDA addr_lo      ; ADDR[7:0]
     STA $C0F1        ; cmd_sram[3]
     LDA size_hi
     STA $C0F1        ; cmd_sram[4]
     LDA size_lo
     STA $C0F1        ; cmd_sram[5]
3. Launch:
     LDA #cs_idx
     STA $C0F5
4. Poll until [$C0F6].7 == 0.
5. Read back:
     ; The hardware wrote the N bytes starting at
     ;   temp_sram[ ((addr_mid & $0E) >> 1) * 512 .. + N-1 ]
     ; i.e. taddr = { addr_mid[3:1], 9'b0 }; recompute the same byte
     ; for $C0F2 (taddr[11:4] = { addr_mid[3:1], 5'b0 }):
     LDA addr_mid
     AND #$0E          ; mask bits [3:1] in positions [3:1]
     ASL : ASL : ASL : ASL  ; shift left 4 → bits in positions [7:5]
     STA $C0F2         ; taddr = byte << 4 = { addr_mid[3:1], 9'b0 }
     LDX size_lo
loop:
     LDA $C0F0         ; auto-increment
     STA dst,X
     INX
     ...               ; for N bytes total
```

> **Implementation tip.** Firmware can pick the 512-byte alignment up
> front and use the same value for ADDR_MID and TADDR — e.g. read every
> sector to `temp_sram[0x000]` by always setting `addr_mid` bits [3:1]
> to 0, then `$C0F2 ← $00`.

### 8.3 Read status (0x05)

```
1. Wait until [$C0F6].7 == 0.
2. Stage:
     LDA #$00
     STA $C0F4
     LDA #$05
     STA $C0F1
3. Launch:
     LDA #cs_idx
     STA $C0F5
4. Poll until [$C0F6].7 == 0.
5. LDA #$01
   STA $C0F4
   LDA $C0F1      ; status byte from the flash
```

### 8.4 Write enable / disable (0x06 / 0x04)

```
1. Wait until [$C0F6].7 == 0.
2. LDA #$00 / STA $C0F4 / LDA #$06 (or $04) / STA $C0F1
3. LDA #cs_idx / STA $C0F5
4. Poll until idle.
```

### 8.5 Sector erase (0x20)

```
1. Issue 0x06 (write enable). Poll.
2. Stage 0x20, ADDR[23:0] into cmd_sram[0..3].
3. STA $C0F5 with cs_idx.
4. Poll until [$C0F6].7 == 0.
5. Optional: poll 0x05 status until WIP bit clears (this is the
   flash's own busy bit, distinct from the engine's busy).
```

### 8.6 Chip erase (0x60)

Identical to 8.5 but the staged opcode is `0x60` and no address is
written.

---

## 9. Integration into `apple2_top`

### 9.1 Address decode contract

The MMU's `cs_C0XX` is asserted for any access to `$C0xx`. The
`spi_flash_master` exposes a `spi_flash_bus_cs` output that is high
**only when the access targets `$C0F0..$C0F6`**:

```
addr_data1   = cs_spi_flash && (cpu_addr == 8'hF0);
addr_data2   = cs_spi_flash && (cpu_addr == 8'hF1);
addr_taddr   = cs_spi_flash && (cpu_addr == 8'hF2);
addr_clkdiv  = cs_spi_flash && (cpu_addr == 8'hF3);
addr_caddr   = cs_spi_flash && (cpu_addr == 8'hF4);
addr_ctrl    = cs_spi_flash && (cpu_addr == 8'hF5);
addr_status  = cs_spi_flash && (cpu_addr == 8'hF6);

spi_flash_bus_cs = (addr_data1 | addr_data2 | addr_taddr | addr_clkdiv
                  | addr_caddr | addr_ctrl  | addr_status) & cpu_rw;
```

`cpu_rw` is included on `spi_flash_bus_cs` because the top-level bus
MUX uses it as a read-side qualifier (matches the convention in
`onboard_io.v`'s `disk_bus_cs`).

### 9.2 `apple2_top` wiring delta

The instantiation slots into `apple2_top.v` next to `onboard_io`:

```verilog
wire        spi_flash_bus_cs;
wire [7:0]  spi_flash_cpu_dout;

spi_flash_master u_spi_flash (
    .clk             (clk),
    .reset_n         (reset_n),
    .cpu_addr        (cpu_addr[7:0]),
    .cpu_din         (cpu_din),
    .cpu_dout        (spi_flash_cpu_dout),
    .cpu_rw          (cpu_rw),
    .cpu_phi         (cpu_phi_pulse),
    .cs_spi_flash    (cs_C0XX),
    .spi_flash_bus_cs(spi_flash_bus_cs),
    .m_spi_mosi      (m_spi_mosi),
    .m_spi_miso      (m_spi_miso),
    .m_spi_sclk      (m_spi_sclk),
    .m_spi_cs0       (m_spi_cs0),
    .m_spi_cs1       (m_spi_cs1),
    .m_spi_cs2       (m_spi_cs2),
    .m_spi_cs3       (m_spi_cs3)
);

// CPU read-data mux gains a third priority leg:
wire [7:0] io_rdata = spi_flash_bus_cs ? spi_flash_cpu_dout :
                      onboard_bus_cs   ? onboard_cpu_dout   :
                      softsw_bus_cs    ? softsw_cpu_dout    :
                                         8'h00;
```

The new SPI flash port leg sits **highest** in the priority chain
because `$C0F0..F6` does not overlap any softswitch or onboard_io
decode — the priority order is therefore observationally equivalent to
any other order, but the chain remains short.

### 9.3 Mutual exclusion with existing decodes

| Range             | Owner             | Notes                              |
|-------------------|------------------|-------------------------------------|
| `$C000..$C08F`    | softswitch / onboard_io | Unchanged                    |
| `$C090..$C0EF`    | onboard_io (comm/disk)  | Unchanged                    |
| `$C0F0..$C0F6`    | **spi_flash_master**    | New                          |
| `$C0F7..$C0FF`    | Unmapped                | Reads 0 (MMU's `io_rdata`=0) |

There is no overlap with any other `$C0xx` decoder; the bus-cs MUX
priority is therefore unambiguous.

---

## 10. Module Partitioning

The IP is decomposed into a top-level shell and five sub-modules,
mirroring the `onboard_io` partitioning style. All files live under
`rtl/spi_flash_master/`.

```
rtl/spi_flash_master/
├── spi_flash_master.v          (top-level wrapper / integration)
├── spi_flash_addr_decode.v     (combinational $C0F0..F6 decode)
├── spi_flash_regs.v            (taddr, caddr, cs_idx, clkdiv, CPU R MUX)
├── spi_flash_engine.v          (FSM + SCLK divider + bit/byte counters
│                                + MISO sync + CS line MUX + SRAM
│                                  access requests)
├── spi_flash_sram_16.v         (16-byte BRAM, bootrom-style)
└── spi_flash_sram_4k.v         (4096-byte BRAM, bootrom-style)
```

### 10.1 Module responsibility matrix

| Module                    | Owns                                                     | Does NOT own                                 |
|---------------------------|-----------------------------------------------------------|----------------------------------------------|
| `spi_flash_master`        | Sub-module instantiation; SRAM access mux; CPU read MUX between regs and SRAM `q`; `spi_flash_bus_cs` | FSM state; SRAM contents; pad logic          |
| `spi_flash_addr_decode`   | Combinational `addr_*` selects                            | Any state                                    |
| `spi_flash_regs`          | `taddr`, `caddr`, `cs_idx`, `clkdiv` registers + auto-increment + register read MUX | SRAM, FSM, SCLK         |
| `spi_flash_engine`        | FSM, `bit_cnt`, `byte_cnt`, `sclk_cnt`, `sclk_q`, `tx_shift`, `rx_shift`, `cs_n_lines`, `busy` | Register state; CPU bus |
| `spi_flash_sram_16`       | 16-byte BRAM cell                                         | Access decision                              |
| `spi_flash_sram_4k`       | 4 KiB BRAM cell                                           | Access decision                              |

### 10.2 Internal interfaces

`spi_flash_master` exposes the following internal wires between
sub-modules:

```
// regs → engine
wire        go_pulse;        // 1-clk pulse on a successful $C0F5 write
wire [1:0]  cs_idx;          // current chip select
wire [7:0]  clkdiv;          // current SCLK divider

// engine → regs
wire        busy;            // status bit 7

// regs → SRAM mux
wire [11:0] cpu_taddr;
wire [3:0]  cpu_caddr;
wire        cpu_temp_wr, cpu_temp_rd;
wire        cpu_cmd_wr,  cpu_cmd_rd;
wire [7:0]  cpu_temp_d,  cpu_cmd_d;

// engine → SRAM mux
wire [11:0] eng_taddr;
wire [3:0]  eng_caddr;
wire        eng_temp_wr, eng_temp_rd;
wire        eng_cmd_wr,  eng_cmd_rd;
wire [7:0]  eng_temp_d,  eng_cmd_d;

// SRAM → top
wire [7:0]  temp_q, cmd_q;
```

The `spi_flash_master` shell drives each SRAM with the engine vector
when `busy=1`, else the CPU vector. The shell's CPU read MUX returns
`temp_q` for `$C0F0`, `cmd_q` for `$C0F1`, and the register-file MUX
for the rest.

---

## 11. Verification considerations (static)

Until simulation is wired up the design must hold up under careful
visual review and Verilator `-Wall` lint. The following invariants must
be obviously true from the code:

1. **One-hot `cpu_dout` MUX**: the `spi_flash_master` shell asserts
   exactly one of (`addr_data1`, `addr_data2`, `addr_taddr`,
   `addr_clkdiv`, `addr_caddr`, `addr_ctrl`, `addr_status`) at a time
   because the decoder compares the full 8-bit `cpu_addr`.
2. **No `wren && rden`**: in `spi_flash_master` the SRAM access mux
   feeds either the CPU vector or the engine vector to a given SRAM
   per cycle; both vectors individually obey "either wren OR rden,
   never both" by construction.
3. **`busy` rises monotonically with `go_pulse`** and falls only when
   the FSM hits IDLE; the regs module never clears `busy` on a CPU
   access. This guarantees the SRAM mux selection cannot toggle
   mid-transfer.
4. **`m_spi_sclk = 0` whenever the FSM is not in a `SHIFT_*` state**.
   Verified by inspection in the engine's combinational output block.
5. **Auto-increment cannot overflow into the wrong buffer**. `taddr` is
   12 bits and `caddr` is 4 bits; both increment with truncation
   (`+1` on Verilog reg of declared width). Wrap is mod-2^N by
   definition.
6. **All four `m_spi_csN` deassert on `reset_n=0`** and stay deasserted
   while `cs_idx`-line is not the currently-selected one during a
   transfer.
7. **`m_spi_miso` is double-flop synchronized** before any combinational
   use.
8. **Verilator lint**: no inferred latches, no `UNUSEDSIGNAL`
   warnings, no `WIDTHEXPAND`/`WIDTHTRUNC` warnings without explicit
   `/* verilator lint_off */` justification.

---

## 12. Open Items / Future Work

1. **Quad SPI / Dual SPI** — not in scope. The interface is single-bit
   MOSI/MISO; firmware that wants Quad mode must drive a different IP
   block.
2. **Suspend/resume** — not supported. A transfer once launched runs to
   completion.
3. **Hardware status interrupt** — not supported. Firmware polls
   `$C0F6`. A future revision could expose a one-clk pulse on the
   busy → idle transition and route it to a CPU IRQ.
4. **Flash-side WIP poll automation** — not supported. Firmware must
   issue 0x05 in a loop after erase/program; the IP does not chain
   commands.
5. **CRC / data scrambling** — not supported. Bytes go through unmodified.

---

## 13. Reference — register quick chart

```
$C0F0  DATA1     R/W   temp_sram[taddr]   (+ auto-inc taddr)
$C0F1  DATA2     R/W   cmd_sram[caddr]    (+ auto-inc caddr)
$C0F2  TADDR     R/W   taddr[11:4]        (low nibble forced to 0 on W)
$C0F3  CLKDIV    R/W   SCLK divider (SCLK_period = 2*(N+1) * clk_period)
$C0F4  CADDR     R/W   caddr[3:0]
$C0F5  CTRL      R/W   W: cs_idx[1:0] + launch; R: {6'h00, cs_idx}
$C0F6  STATUS    R     {busy, 7'b0}
```

---

## 14. Reference — flash command quick chart

```
0x02  Page program          CMD + ADDR(3) + 256 data
                            data source = temp_sram[{addr[11:8], byte_idx[7:0]}]
                            (addr[11:8] == cmd_sram[2][3:0] == ADDR_MID low nibble)
0x03  Read data             CMD + ADDR(3); RX size16 bytes
                            data dest   = (temp_sram[{addr[11:9], 9'b0}] + byte_idx) mod 4096
                            (addr[11:9] == cmd_sram[2][3:1] == ADDR_MID[3:1])
0x04  Write disable         CMD
0x05  Read status           CMD; RX 1 byte → cmd_sram[1]
0x06  Write enable          CMD
0x20  Sector erase          CMD + ADDR(3)
0x60  Chip erase            CMD
```

---

## 15. Design clarifications captured from the proposal review

These are the open points that were raised against the original
proposal and the decisions that drove this document.

| #  | Topic                         | Decision (driven by user response)                                            |
|----|------------------------------|-------------------------------------------------------------------------------|
| q1 | cmd/data SRAM size            | **16 bytes (4-bit addr)**. The proposal's "5 bits address" is a typo.        |
| q2 | SPI clock generation          | **Programmable 8-bit divider at `$C0F3`** (SCLK_period = `2*(N+1) * clk_period`); reset value `0x03`. |
| q3 | `$C0F0` / `$C0F1` auto-inc    | **Yes — post-increment on both reads and writes**, wraps mod buffer size.    |
| q4 | SPI signaling                 | **Mode 0 (CPOL=0, CPHA=0), MSB-first, sample on SCLK rising edge.**          |
| q5 | `$C0F3` usage                 | **SPI clock divider** (see q2).                                              |
| q6 | CPU access during `busy=1`    | **Allowed but undefined.** SRAM-port mux is owned by the engine; CPU writes to `$C0F0`/`$C0F1` are silently dropped, reads return whatever BRAM `q` happens to hold. CPU writes to `$C0F5` are dropped. Reads of `$C0F6` always work. |

---

End of design document.
