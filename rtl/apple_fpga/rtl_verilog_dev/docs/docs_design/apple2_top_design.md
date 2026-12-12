# Apple II / IIGS Top-Level Integration — Reference Document

**Date**: 12 May 2026
**Module**: `apple2_top` — [rtl/apple2_top.v](../../rtl/apple2_top.v)
**Status**: Integrated, lint-clean (Verilator 5.045, `-Wall`)
**Related**:
- [apple2_memory_design.md](apple2_memory_design.md)
- [apple2_video_design.md](apple2_video_design.md)
- [softswitch_design.md](softswitch_design.md)
- [onboard_io_design_2026-03-23.md](onboard_io_design_2026-03-23.md)
- [apple2_cosim_strategy.md](apple2_cosim_strategy.md) (Verilator + C co-simulation)
- [../docs_architecture/apple2-disk-ii-reference.md](../docs_architecture/apple2-disk-ii-reference.md) (Disk II hardware reference)

---

## 1. Purpose

`apple2_top` is the integration wrapper that composes the four Apple II /
IIGS core blocks into a single device suitable for FPGA implementation.
It owns:

- Inter-module wiring of every soft-switch signal (`SW_*`) produced by
  `softswitch` and consumed by `apple2_memory`.
- The CPU-side bus mux that arbitrates which peripheral drives the CPU
  read data on a given access to `$C0xx`.
- Conversion of the level-style `cpu_clk` into the one-cycle pulse
  (`cpu_phi_pulse`) required by `softswitch` and `onboard_io`.
- Width adaptation between the 4-bit `SW_BANK_SEL` exported by the
  current `softswitch` and the 8-bit input expected by `apple2_memory`
  (per memory design §7.7).

It does **not** own:

- The CPU core (65816 sits outside).
- The SDRAM controller PHY (`mem_*` ports go to the external SDRAM block).
- The clock-domain crossing for `cpu_clk` itself (assumed already in the
  `clk` domain at the top boundary).

---

## 2. Module Composition

```
                        ┌───────────────────────────────────────────┐
                        │              apple2_top                    │
   cpu_clk        ──────┤                                            │
   cpu_addr[23:0] ──────┤   ┌──────────────────┐                     │──► mem_addr/rd/wr/wdata
   cpu_din[7:0]   ──────┤   │  apple2_memory   │                     │──◄ mem_rdata/valid
   cpu_dout[7:0]  ◄──────┤   │  (MMU+arbiter+   │                     │
   cpu_rw         ──────┤   │   video DMA +    │◄── io_rdata          │
   mem_ready      ◄──────┤   │   boot ROM)      │── cs_C0XX           │──► video_data_out
                        │   └─────▲────────────┘                     │──► video_data_valid
                        │         │ SW_* (from softswitch)           │──► SW_HIRES_out / SW_TEXT_out
                        │         │                                  │──► vc[9:0] (raw VGA line, verif.)
                        │         │             ┌────────────────┐   │
                        │         └─────────────┤  softswitch    │   │
                        │                       │  ($C000..$C08F)│   │
                        │                       └──────▲─────────┘   │
                        │                              │             │
                        │                              │ cs_C0XX     │
                        │                       ┌──────┴─────────┐   │
                        │                       │   onboard_io   │   │──► spi_miso / speaker / cassette
                        │                       │  (keyboard,    │   │──◄ spi_sck / mosi / cs_n / btn / cassette_in
                        │                       │   paddles,     │   │
                        │                       │   comm, SPI,   │   │
                        │                       │   Disk II s6)  │   │
                        │                       └────────────────┘   │
                        └───────────────────────────────────────────┘
```

---

## 3. Port Contract

The top exposes every signal needed to drive the design from outside the
core: the CPU bus, the SDRAM bus, the SPI host port, the analog-style
inputs (paddles, cassette, buttons), and a flat fan-out of the
soft-switch state for the external video generator and clock controller.

### 3.1 Clocks and reset

| Signal     | Dir | Width | Description                                       |
|------------|-----|-------|---------------------------------------------------|
| `clk`      | in  | 1     | 100.7 MHz system clock                            |
| `reset_n`  | in  | 1     | Active-low, async assert / sync deassert         |
| `cpu_clk`  | in  | 1     | CPU bus phase. Level signal; edge detected here. |

### 3.2 CPU bus

| Signal       | Dir | Width | Description                                    |
|--------------|-----|-------|------------------------------------------------|
| `cpu_addr`   | in  | 24    | 65816 logical address                          |
| `cpu_din`    | in  | 8     | CPU write data                                 |
| `cpu_dout`   | out | 8     | CPU read data (combinational mux output)       |
| `cpu_rw`     | in  | 1     | 1 = read, 0 = write                            |
| `mem_ready`  | out | 1     | Low while a CPU read is outstanding (cache miss)|

### 3.3 Video

The video pixel generator (`apple2_video`, see
[apple2_video_design.md](apple2_video_design.md)) is now instantiated
*inside* `apple2_top`.  The `video_data_*`, `SW_HIRES_out`, `SW_TEXT_out`,
`video_char_line`, and `vc` outputs are exposed for monitoring / test
purposes but are also consumed internally by `apple2_video`.  The
`video_data_req`, `v_blanking`, and `v_scan_line` signals — formerly
top-level inputs from an external generator — are now internal wires
driven by `apple2_video` back to `apple2_memory`.

| Signal             | Dir | Width | Description                              |
|--------------------|-----|-------|------------------------------------------|
| `video_data_out`   | out | 32    | 32-bit packed video word (informational) |
| `video_data_valid` | out | 1     | Pulse: word loaded into video FIFO       |
| `video_char_line`  | out | 3     | Character row within current text line   |
| `SW_HIRES_out`     | out | 1     | HIRES after mixed-mode override          |
| `SW_TEXT_out`      | out | 1     | TEXT after mixed-mode override           |
| `vc`               | out | 10    | Raw VGA line counter 0..524 (verification / monitoring). Sourced from `apple2_video.vga_timing`; `v_scan_line` used internally is `vc[8:0]`. |
| `vga_r`            | out | 4     | RGB444 red nibble                        |
| `vga_g`            | out | 4     | RGB444 green nibble                      |
| `vga_b`            | out | 4     | RGB444 blue nibble                       |
| `vga_hsync`        | out | 1     | VGA horizontal sync (active-low)         |
| `vga_vsync`        | out | 1     | VGA vertical sync (active-low)           |
| `vga_de`           | out | 1     | VGA data-enable                          |
| `irq_vbl`          | out | 1     | Vertical-blank interrupt (one-clk pulse) |
| `irq_scanline`     | out | 1     | SHR scan-line interrupt (one-clk pulse)  |

### 3.4 SDRAM

| Signal           | Dir | Width | Description                                |
|------------------|-----|-------|--------------------------------------------|
| `mem_addr`       | out | 24    | Physical address                           |
| `mem_rd`         | out | 1     | Read strobe                                |
| `mem_wr`         | out | 1     | Write strobe                               |
| `mem_wdata`      | out | 8     | Write data byte                            |
| `mem_rdata`      | in  | 32    | Read data word                             |
| `mem_done`       | in  | 1     | Pulse: SDRAM transaction complete (read *or* write). `mem_rdata` is only meaningful when the completed transaction was a read. |

### 3.5 SPI slave (host port)

| Signal      | Dir | Width | Description                          |
|-------------|-----|-------|--------------------------------------|
| `spi_sck`   | in  | 1     | SPI clock (from external master)     |
| `spi_mosi`  | in  | 1     | SPI MOSI                             |
| `spi_miso`  | out | 1     | SPI MISO                             |
| `spi_cs_n`  | in  | 1     | SPI chip select (active low)        |

### 3.6 Audio / cassette / buttons

| Signal         | Dir | Width | Description                       |
|----------------|-----|-------|-----------------------------------|
| `speaker_out`  | out | 1     | Speaker toggle ($C030)            |
| `cassette_out` | out | 1     | Cassette output toggle ($C020)   |
| `cassette_in`  | in  | 1     | Cassette data input               |
| `btn0/1/2`     | in  | 1     | Joystick / open-apple buttons     |

### 3.7 Soft-switch visibility (consumed by video gen / clock control)

| Signal           | Dir | Width | Source                       |
|------------------|-----|-------|------------------------------|
| `SW_80COL`       | out | 1     | softswitch                   |
| `SW_ALTCHARSET`  | out | 1     | softswitch                   |
| `SW_PAGE2`       | out | 1     | softswitch                   |
| `SW_MIXED`       | out | 1     | softswitch                   |
| `SW_AN0..AN2`    | out | 1     | softswitch                   |
| `SW_DHIRES`      | out | 1     | softswitch                   |
| `SW_SHR_EN`      | out | 1     | softswitch (NEWVIDEO[7])     |
| `SW_SHR_MONO`    | out | 1     | softswitch (NEWVIDEO[5])     |
| `SW_MONOCOLOR`   | out | 1     | softswitch ($C021)           |
| `SW_TBCOLOR`     | out | 8     | softswitch ($C022)           |
| `SW_CPU_SPEED`   | out | 1     | softswitch ($C036)           |
| `SW_LC_PREWRITE` | out | 1     | softswitch (LC diag)         |

### 3.8 Bus-headroom telemetry

Forwarded from `apple2_memory` / `mmu_arbiter` (see
[apple2_memory_design.md §5.5](apple2_memory_design.md)). Intended for
an external clock-control block that raises `cpu_clk` when
`SW_CPU_SPEED` is asserted.

| Signal              | Dir | Width | Description                                                                                                                              |
|---------------------|-----|-------|------------------------------------------------------------------------------------------------------------------------------------------|
| `bus_slack_cycles`  | out | 8     | Number of `clk`s in the last full `cpu_clk` period where the SDRAM bus was idle. Saturates at `8'hFF`. Refreshed on each `cpu_clk` edge. |
| `bus_overrun`       | out | 1     | Sticky. Set when a bus slot could not start because the previous transaction of the same class was still in flight.                      |
| `bus_overrun_clr`   | in  | 1     | Write-1-clear pulse for `bus_overrun`. Also cleared by `reset_n`.                                                                        |

---

## 4. CPU Read-Data Mux

When the CPU performs a read in the `$C0xx` page, the MMU asserts
`cs_C0XX` and routes its `io_rdata` input to the CPU. The top combines
the two peripheral data streams into a single `io_rdata` byte for the
MMU:

```
io_rdata = onboard_bus_cs ? onboard_cpu_dout :
           softsw_bus_cs  ? softsw_cpu_dout  :
                            8'h00;
```

For all other addresses the MMU drives the CPU bus from SDRAM, the boot
ROM overlay, or the cache. `cpu_dout` is therefore driven solely by
`mmu_cpu_dout`.

### 4.1 Bus-cs mutual exclusion

The peripheral decoders are designed so that `onboard_bus_cs` and
`softsw_bus_cs` are mutually exclusive on every legal access:

| Address range            | Reads          | Writes                |
|--------------------------|----------------|-----------------------|
| `$C000`                  | onboard (KBD)  | softswitch (CLR80COL) |
| `$C001`–`$C00F`          | softswitch     | softswitch            |
| `$C010`                  | onboard (KBDSTRB) | onboard (clear) + softswitch (none) |
| `$C011`–`$C01F`          | softswitch     | onboard (mirrored strobe-clear, read mux unused) |
| `$C020`                  | onboard (cassette toggle) | onboard       |
| `$C021`–`$C029`          | softswitch     | softswitch            |
| `$C030`                  | onboard (speaker toggle) | onboard         |
| `$C035`,`$C036`,`$C04E`,`$C04F` | softswitch | softswitch     |
| `$C050`–`$C05F`          | softswitch     | softswitch            |
| `$C060`–`$C067`          | onboard        | onboard               |
| `$C068`,`$C073`,`$C080`–`$C08F` | softswitch | softswitch     |
| `$C070`–`$C07F`          | onboard (paddle trigger, any access; cpu_dout = 0) | onboard (paddle trigger) |
| `$C09x`,`$C0Ax`,`$C0Cx`,`$C0Dx` ending in 6/7 | onboard | onboard |
| `$C0E0`–`$C0EF`          | onboard (Disk II slot 6) | onboard (Disk II slot 6) |
| Undecoded $C0xx          | none (→ `8'h00`) | none               |

The shared $C01x mirroring: every write in $C010–$C01F clears the
keyboard strobe (per IIe spec); only $C010 reads return KBDSTRB. Status
reads ($C011–$C01F) are owned by softswitch. The onboard_io decode was
narrowed accordingly (`addr_ss_kbd_strb = $C010 read-only` for bus-cs)
so that softswitch wins the read path on the status range.

**$C070–$C07F (paddle trigger)**: Changed 13 May 2026 to trigger on any
access (read or write), matching reference hardware. See
[onboard_io_design_2026-03-23.md §6.4](onboard_io_design_2026-03-23.md).

**$C0E0–$C0EF (Disk II slot 6)**: Added 13 May 2026. The onboard_io
module now decodes and owns the slot-6 Disk II soft switches; the SPI
master supplies nibble data via SPI registers `0x10` (status RO) and
`0x11` (data R/W). The slot-6 boot PROM at `$C600`–`$C6FF` is provided
by `apple2_memory` via the slot-ROM region.

### 4.2 CPU-phi pulse

`cpu_clk` is a level signal from the CPU clock domain. The top derives
a single `clk`-cycle pulse (`cpu_phi_pulse`) on each rising edge:

```verilog
reg cpu_clk_d;
always @(posedge clk or negedge reset_n)
    if (!reset_n) cpu_clk_d <= 0;
    else          cpu_clk_d <= cpu_clk;
wire cpu_phi_pulse = cpu_clk && !cpu_clk_d;
```

`cpu_phi_pulse` qualifies every state update in `softswitch` and
`onboard_io`. The MMU performs its own edge detection internally on
`cpu_clk`, so the level signal is passed straight through.

---

## 5. Soft-Switch Routing

The `SW_*` signals exported by `softswitch` fan out as follows:

| Signal         | → `apple2_memory` | → top output | → external video |
|----------------|:----------------:|:------------:|:----------------:|
| `SW_80STORE`   | ✓                |              |                  |
| `SW_RAMRD`     | ✓                |              |                  |
| `SW_RAMWRT`    | ✓                |              |                  |
| `SW_INTCXROM`  | ✓                |              |                  |
| `SW_ALTZP`     | ✓                |              |                  |
| `SW_INTC3ROM`  | ✓                |              |                  |
| `SW_80COL`     |                  | ✓            | ✓                |
| `SW_ALTCHARSET`|                  | ✓            | ✓                |
| `SW_TEXT`      | ✓                |              | (via TEXT_out)   |
| `SW_MIXED`     | ✓                | ✓            | ✓                |
| `SW_PAGE2`     | ✓                | ✓            | ✓                |
| `SW_HIRES`     | ✓                |              | (via HIRES_out)  |
| `SW_AN0..AN2`  |                  | ✓            | ✓                |
| `SW_DHIRES`    |                  | ✓            | ✓                |
| `SW_SHR_EN`    | ✓ (as SW_SHR)    | ✓            | ✓                |
| `SW_SHR_MONO`  |                  | ✓            | ✓                |
| `SW_MONOCOLOR` |                  | ✓            | ✓                |
| `SW_TBCOLOR`   |                  | ✓            | ✓                |
| `SW_BOOTROM`   | ✓                |              |                  |
| `SW_ROMWRT`    | ✓                |              |                  |
| `SW_SHADOW`    | ✓                |              |                  |
| `SW_BANK_SEL`  | ✓ (4→8 padded)   |              |                  |
| `SW_LCRAM`     | ✓                |              |                  |
| `SW_LCBNK2`    | ✓                |              |                  |
| `SW_LCWRT`     | ✓                |              |                  |
| `SW_LC_PREWRITE`|                 | ✓            |                  |
| `SW_CPU_SPEED` |                  | ✓            |                  |

### 5.1 BANK_SEL width

The current `softswitch` exports a 4-bit `SW_BANK_SEL` (RamWorks-style,
16 banks); the new `apple2_memory` expects 8 bits (per design §7.7).
The top zero-extends:

```verilog
wire [7:0] sw_bank_sel_8 = {4'b0, sw_bank_sel_4};
```

Widening `softswitch` to a full 8-bit `$C073` write is tracked in
[softswitch_design.md](softswitch_design.md) §16 item 6.

---

## 6. Reset and Power-On Behavior

All three sub-modules use `posedge clk or negedge reset_n` with
asynchronous assertion and synchronous deassertion. On `reset_n = 0`:

| Module          | Initial state                                         |
|-----------------|-------------------------------------------------------|
| `apple2_memory` | Caches invalidated; arbiter idle; FIFO drained.       |
| `softswitch`    | Power-on defaults (TEXT=1, BOOTROM=1, LCBNK2=1, TBCOLOR=`$F0`, NEWVIDEO=`$00`, all others 0). |
| `onboard_io`    | All registers cleared; MISO low; SPI shift idle.     |

When `reset_n` deasserts:

1. `SW_BOOTROM` = 1, so the MMU overlays the boot ROM at the top of the
   address space.
2. The CPU fetches its reset vector through the boot ROM.
3. Stage-1 firmware can now access SDRAM via the MMU's translation, the
   keyboard via SPI + `$C000`, and soft switches via writes to `$C0xx`.

---

## 7. Build / Lint

The integrated design passes Verilator 5.045 `--lint-only -Wall` with no
warnings. All Verilator work is driven by `./rtl/build.sh`:

```sh
cd rtl && ./build.sh apple2_top.v
```

The equivalent manual invocation (for reference) is:

```sh
verilator --lint-only -Wall --top-module apple2_top \
    -y rtl -y rtl/mmu -y rtl/apple2_video -y rtl/onboard_io \
    rtl/apple2_top.v rtl/apple2_memory.v \
    rtl/softswitch.v rtl/onboard_io.v \
    rtl/bootrom.v \
    rtl/onboard_io/io_addr_decode.v rtl/onboard_io/io_spi_slave.v \
    rtl/onboard_io/io_keyboard.v   rtl/onboard_io/io_paddles.v \
    rtl/onboard_io/io_buttons.v    rtl/onboard_io/io_audio_cass.v \
    rtl/onboard_io/io_comm_channels.v rtl/onboard_io/io_disk_ii.v \
    rtl/mmu/mmu_addr_shuffle.v rtl/mmu/mmu_arbiter.v \
    rtl/mmu/mmu_cpu_cache.v   rtl/mmu/mmu_cpu_xlate.v \
    rtl/mmu/mmu_shr_sequencer.v rtl/mmu/mmu_video_addr.v
```

---

## 8. Known Issues / Future Work

1. **`SW_BANK_SEL` width** — currently 4 bits in `softswitch`, widened
   to 8 with zero-extension in the top. Expand `softswitch` to 8 bits
   when 16-MB aux addressing is required.
2. **VGCINT / SCANINT** — not implemented in `softswitch`
   (design §13). Required for scan-line interrupts.
3. ~~**Paddle trigger ($C070)** — write-only (per onboard_io design §6.4
   divergence). Software relying on read-triggered paddles will not
   work.~~ ✅ 13 May 2026 — trigger now fires on any access.
4. **$C010 read does not clear keyboard strobe** — onboard_io currently
   clears the strobe only on $C010–$C01F **writes** (design §6.1). Real
   IIe also clears on read. Cosmetic deviation for the present target.
5. **`SW_MIXED` consumer** — wired to MMU and exposed at top; the MMU
   uses `SW_MIXED` only for the legacy mixed-mode TEXT/HIRES override
   inside the line range $C0..$FF. SHR mode ignores it.
6. **No interrupt aggregation** — the comm channels and video do not
   feed an interrupt line. Add when an IRQ controller is integrated.

---
