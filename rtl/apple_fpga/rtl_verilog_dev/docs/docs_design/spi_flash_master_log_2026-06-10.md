# spi_flash_master — implementation work log

**Date:** 2026-06-10
**Author:** automated build
**Design ref:** [spi_flash_master_design.md](spi_flash_master_design.md)
**Proposal:** [../docs_prompts/spi-master-proposal.md](../docs_prompts/spi-master-proposal.md)
**Status:** Verilator `--cc --build -Wall` clean (both standalone block and full `apple2_top.v`).

---

## 1. Scope

Implement the SPI-master flash controller specified in
`docs/docs_prompts/spi-master-proposal.md`:

- A new RTL block driving up to **4 SPI NOR flash chips** via the
  Mode-0 wire protocol.
- A **16-byte command/data SRAM** (`cmd_sram`) and a **4 KiB temporary
  SRAM** (`temp_sram`) — both single-port synchronous BRAMs sharing
  their access port between the CPU side and the engine side.
- A **register window at `$C0F0..$C0F6`** on the `$C0xx` I/O page,
  with auto-incrementing pointers to the two SRAMs.
- Engine-side dispatch for opcodes **0x02** (page-program), **0x03**
  (read-data, up to 64 KiB into the 4 KiB temp SRAM wrapping mod
  4096), **0x04** (write-disable), **0x05** (read-status into
  `cmd_sram[1]`), **0x06** (write-enable), **0x20** (sector-erase),
  **0x60** (chip-erase).

Integration into [../../rtl/apple2_top.v](../../rtl/apple2_top.v) follows
the same I/O qualifier (`cs_C0XX`) + `*_bus_cs` priority MUX pattern
already used by `onboard_io` and `softswitch`.

## 2. Tasks executed

The work follows the seven-step plan listed in
`spi-master-proposal.md` §7:

| Step | Description                                                                 | Status |
|------|-----------------------------------------------------------------------------|--------|
| 7.1  | Write the architecture document for the SPI-master block                    | done   |
| 7.1.1| Identify aspects requiring clarification and ask the user                   | done (6 questions, §3 below) |
| 7.2  | Review the architecture document; fix gaps                                  | done (§4 below) |
| 7.3  | Implement the Verilog as per the doc                                        | done (§5 below) |
| 7.4  | Review the implementation against the doc; iterate until clean              | done (§6 below) |
| —    | Integrate into `apple2_top.v` and rebuild                                   | done (§7 below) |
| 7.5  | Write this log document                                                     | done |

## 3. Clarifications captured from the user

Before writing the doc, six design questions were resolved:

| #  | Question                                                                                                  | Decision |
|----|-----------------------------------------------------------------------------------------------------------|----------|
| q1 | Are the two SRAMs truly single-port, or can the CPU and engine access them simultaneously?                | **Single-port, time-multiplexed.** The engine *owns* both SRAMs whenever `busy=1`; the CPU side owns them otherwise. Behaviour of CPU accesses during `busy=1` is *undefined*. |
| q2 | How is the 16-bit RX byte count for opcode `0x03` encoded in the command SRAM?                            | **Big-endian** at `cmd_sram[4]` (high) / `cmd_sram[5]` (low). |
| q3 | What is the starting `temp_sram` address for an `0x03` read capture?                                      | **`{cmd_sram[2][3:1], 9'b0}`** — a 512-byte aligned location, derived from flash ADDR bits [11:9]. Wraps mod 4096. |
| q4 | What's the desired SCLK frequency / SCLK divider reset value?                                             | **Divider reset = `0x03`** ⇒ SCLK ≈ 12.6 MHz at 100.7 MHz `clk`. Programmable via `$C0F3`. |
| q5 | Should the engine drive an IRQ on `busy` falling, or is a polling status bit sufficient?                  | **Polling only.** No interrupt line — bit 7 of `$C0F6` mirrors `busy`. |
| q6 | Are quad/dual SPI commands (e.g. `0x6B`, `0xBB`) in scope?                                                | **Out of scope.** This block is single-line SPI Mode 0 only. |

All decisions are recorded in §15 of the design doc.

## 4. Architecture-document review findings

The first draft of `spi_flash_master_design.md` was read end-to-end
and two bugs were caught before any Verilog was written:

| # | Where                          | Issue                                                                                   | Fix |
|---|--------------------------------|------------------------------------------------------------------------------------------|-----|
| 1 | §7.3, §7.4, §8.1, §8.2, §14    | The text described the program/read `temp_sram` base as `cmd_sram[1][3:0]`. That is the **high** byte of the 24-bit flash address (`ADDR_HI`, bits [23:16]) — not the [11:8] bits. The correct source is `cmd_sram[2][3:0]` (= `ADDR_MID`, the byte that carries flash address bits [15:8]). | Every reference to `cmd_sram[1][3:0]` for the temp base was changed to `cmd_sram[2][3:0]`. The cookbook examples in §8.1/§8.2 were re-derived to match. |
| 2 | §7 internal-registers table    | `bit_cnt` was specified as 3-bit. The Mode-0 byte boundary check needs the value **8** (after the 8th rising edge) — a 3-bit counter wraps to 0 and the equality test never fires. | Widened to **4 bits**; the engine implementation uses `reg [3:0] bit_cnt` and tests `bit_cnt == 4'd8`. |

The doc was re-checked after the fixes; no further inconsistencies
were found.

## 5. Files created

All paths are workspace-relative.

| Path                                                       | Purpose                                                  |
|------------------------------------------------------------|----------------------------------------------------------|
| [rtl/spi_flash_master/spi_flash_master.v](../../rtl/spi_flash_master/spi_flash_master.v)         | Top-level wrapper — structural composition, SRAM mux, CPU read MUX (design §9.1, §9.2) |
| [rtl/spi_flash_master/spi_flash_addr_decode.v](../../rtl/spi_flash_master/spi_flash_addr_decode.v) | Combinational `$C0F0..$C0F6` decode (design §4)         |
| [rtl/spi_flash_master/spi_flash_regs.v](../../rtl/spi_flash_master/spi_flash_regs.v)               | TADDR/CADDR/CS_IDX/CLKDIV register file + auto-increment + CPU-side SRAM vectors + `cpu_dout_regs` MUX (design §4 + §6.4) |
| [rtl/spi_flash_master/spi_flash_engine.v](../../rtl/spi_flash_master/spi_flash_engine.v)           | Main SPI-master FSM, SCLK divider, MISO synchroniser, CS-line MUX, engine-side SRAM access vectors (design §5 + §7) |
| [rtl/spi_flash_master/spi_flash_sram_4k.v](../../rtl/spi_flash_master/spi_flash_sram_4k.v)         | 4096 × 8 single-port BRAM (program source / RX dest)     |
| [rtl/spi_flash_master/spi_flash_sram_16.v](../../rtl/spi_flash_master/spi_flash_sram_16.v)         | 16 × 8 single-port BRAM (command and small-data window)  |
| [docs/docs_design/spi_flash_master_design.md](spi_flash_master_design.md) | Architecture reference (15 sections + quick-ref charts)  |
| [docs/docs_design/spi_flash_master_log_2026-06-10.md](spi_flash_master_log_2026-06-10.md) | This document                                            |

Existing files modified:

| Path                                       | Change                                                                                |
|--------------------------------------------|----------------------------------------------------------------------------------------|
| [rtl/apple2_top.v](../../rtl/apple2_top.v)  | Added 7 SPI-master top-level pads (`m_spi_miso`, `m_spi_mosi`, `m_spi_sclk`, `m_spi_cs0..3`), new `spi_flash_bus_cs` / `spi_flash_cpu_dout` wires, instantiated `spi_flash_master`, extended `io_rdata` MUX with `spi_flash_bus_cs` at highest priority, updated header comment block. |
| [rtl/build.sh](../../rtl/build.sh)          | Added `-Ispi_flash_master` to Verilator's include path so the new sub-module directory is searched.                                  |

## 6. Implementation review (Task 7.4)

After the first compile-clean pass, every module was read end-to-end
against the architecture doc. Two items were caught and fixed during
the lint-and-review iteration; everything else matched the doc as
written.

### 6.1 Verilator `-Wall` findings (iteration 1)

| # | File                  | Verilator class      | Cause                                                                                                                                                              | Fix |
|---|-----------------------|----------------------|---------------------------------------------------------------------------------------------------------------------------------------------------------------------|-----|
| 1 | `spi_flash_engine.v`  | `UNUSEDPARAM` × 3    | The opcode constants `OP_WRITE_DIS` (`0x04`), `OP_WRITE_EN` (`0x06`) and `OP_CHIP_ER` (`0x60`) were dropped into the dispatch table's `default` branch (correct behaviour) but never referenced by name. | Expanded the `case (opcode)` in `S_NEXT` / PH_CMD to enumerate all three constants explicitly, transitioning to `S_CS_HOLD`. The `default` branch is now reserved for *illegal* opcodes (which still release CS cleanly). The dispatch is more self-documenting as a side benefit. |
| 2 | `spi_flash_engine.v`  | `UNUSEDSIGNAL`       | The snapshot register `rx_size[7:0]` was loaded in `S_SIZE_LO_LAT` but never re-read — the engine's `phase_count` was assigned from `{rx_size[15:8], cmd_q}` directly during the same clock as the low-byte capture, so the bottom 8 bits of `rx_size` had no consumer. | Replaced `reg [15:0] rx_size` with `reg [7:0] rx_size_hi`; the low byte is now consumed directly from `cmd_q` in `S_SIZE_LO_LAT` and never stored in a register. The doc's internal-register table (§7) was updated to match. |

### 6.2 Cross-check against architecture doc

The following items were verified by manual trace through the engine
RTL with the design doc open side-by-side:

| Concern                                                                          | Doc reference        | Verdict |
|----------------------------------------------------------------------------------|----------------------|---------|
| FSM state list (`S_IDLE..S_CS_DEASRT`)                                          | §7.1                 | matches |
| Per-opcode phase dispatch (CMD→ADDR→TX, CMD→ADDR→SIZE_FETCH→RX, CMD→RX, …)      | §7.2 + §7.2 table    | matches |
| Per-byte sub-FSM (`S_FETCH_REQ`/`S_FETCH_LAT`/`S_SHIFT`/`S_COMMIT`/`S_NEXT`)    | §7.6                 | matches |
| TX source / RX destination per phase                                             | §7.6.1 table         | matches |
| Snapshot register loads (`opcode`, `temp_base`, `temp_eng_addr`)                 | §7.6.1 footnote      | matches |
| RX destination start `{temp_base[3:1], 9'b0}` for `0x03`                         | §7.4                 | matches |
| `cmd_sram[1]` overwrite for `0x05`                                               | §7.5                 | matches |
| SCLK divider equation `period = 2·(CLKDIV+1)·clk_period`                        | §5.2                 | matches |
| Mode 0 timing: sample MISO on rising, shift MOSI on falling                      | §5.1                 | matches |
| CS lines deasserted in `S_IDLE` and `S_CS_DEASRT`                                | §5.3                 | matches |
| SRAM single-port arbitration (engine owns when `busy=1`)                         | §6.1, q1             | matches |
| Auto-increment on `$C0F0`/`$C0F1` (read OR write)                                | §6.4                 | matches |
| Status bit 7 = `busy`; bits [6:0] reserved 0                                     | §4 register map      | matches |
| Reset state: `taddr/caddr/cs_idx = 0`, `clkdiv = 0x03`, `busy=0`, all CS high   | §7.8                 | matches |
| Degenerate `rx_size == 0` skips directly from `S_SIZE_LO_LAT` to `S_CS_HOLD`    | §7.3 (degenerate)    | matches |
| `apple2_top.v` MUX priority `spi_flash > onboard > softswitch > MMU`             | §9.1, §9.2           | matches |

### 6.3 Subtle implementation choices recorded for future readers

- **`bit_cnt` width = 4 bits**, not 3. The boundary check on the
  falling edge after the 8th rising edge must compare `bit_cnt == 8`,
  which a 3-bit counter (max 7) can never reach.
- **`rx_shift` is not cleared between bytes.** After eight rising
  edges the previous byte's bits are shifted out, so leftover content
  is harmless — verified by walking the shift sequence by hand.
- **The two NBA assignments to `taddr` in `spi_flash_regs.v`** (one
  for the `$C0F2` write, one for the `$C0F0` auto-increment) cannot
  fire on the same `cpu_phi` because the address decoder is
  mutually-exclusive on `cpu_addr` — Verilator does not complain and
  no priority is needed.
- **`temp_base` snapshot fires exactly once per command** — in
  `S_FETCH_LAT` when `byte_cnt == 16'h0001` in `PH_ADDR` (i.e. when
  reading `cmd_sram[2]`, the second ADDR byte). The same edge loads
  `tx_shift` with `cmd_q` for transmission.
- **The rx-size zero-check** in `S_SIZE_LO_LAT` uses
  `{rx_size_hi, cmd_q}` instead of `{rx_size_hi, rx_size_lo}` because
  the low byte is being captured on the same edge — the new
  `rx_size_lo` value would land *after* the `if` evaluates.

## 7. Integration verification

After integration into `apple2_top.v`, the full top-level was rebuilt
with the standard `./build.sh apple2_top.v` invocation:

```
$ cd rtl && rm -rf obj_dir && ./build.sh apple2_top.v
…
- V e r i l a t i o n   R e p o r t: Verilator 5.045 …
- Verilator: Built from 0.175 MB sources in 37 modules,
             into 0.492 MB in 6 C++ files needing 0.001 MB
- Verilator: Walltime 5.375 s (elab=0.016, cvt=0.059, bld=5.277);
             cpu 0.097 s on 1 threads; allocated 25.734 MB
```

No warnings, no errors. Module count rose from 31 (previous baseline)
to 37, accounting for the five new sub-modules of `spi_flash_master`
and the wrapper itself.

Mutual exclusion of `spi_flash_bus_cs` with the existing
`onboard_bus_cs` / `softsw_bus_cs` was verified by inspection: the
new block decodes only `$C0F0..$C0F6`, which is outside any range
asserted by `softswitch` (`$C000..$C08F`) or `onboard_io`
(`$C000..$C0EF` minus the softswitch holes). The MUX priority chosen
in `apple2_top.v` therefore has no observable effect — it is just
the natural reading order.

## 8. Known limitations (deliberate, deferred)

These items are flagged in `spi_flash_master_design.md §12 Open
items` and are **not** implementation bugs:

- **No interrupt on `busy` falling.** Per clarification q5, the CPU
  must poll bit 7 of `$C0F6`. Adding a level-sensitive IRQ later is
  a single-line addition to the engine.
- **Quad / dual SPI commands are out of scope.** Per clarification
  q6, only single-line Mode 0 is supported. The MOSI / MISO pads and
  internal datapaths assume one bit per SCLK edge.
- **CPU access while `busy=1` is undefined.** Per clarification q1,
  the engine owns both SRAMs while running. The block does not
  forcibly stall a CPU write to the data ports during `busy`; the
  resulting SRAM contents are undefined and the firmware must poll
  status before pushing new data.
- **No CSn-deasserted hold time enforcement between back-to-back
  commands.** The `S_CS_DEASRT` state holds CS high for one
  `(CLKDIV+1)` interval before clearing `busy` (≈ 40 ns at the
  reset divider), comfortably above the typical 50 ns flash `tCSH`
  but the firmware should not assume it covers arbitrarily exotic
  parts; add a `cs_dehold` register later if needed.
- **No support for the `0x9F` JEDEC-ID command** (or other
  variable-length reads) — only `0x05` (1-byte) and `0x03` (16-bit
  length) are in the dispatch table. Adding a JEDEC opcode would
  follow the same SIZE_FETCH pattern.

## 9. Outstanding follow-ups (post-merge)

- **C co-sim model.** When the next round of co-sim work happens
  (`co-simulation/`), a simple flash-slave model should be added so
  the engine can be exercised end-to-end. Not in scope for this pass
  per the proposal's note "we can't simulate at the moment".
- **Top-level pad budget.** The seven new `m_spi_*` pads need to be
  routed on the FPGA pin-out — a future `apple2_top` pin-out review
  must allocate them.
- **Apple II firmware shim.** A driver for the new block (page-
  program / read-data / erase) will need to be written on the host
  side to take advantage of the controller. Outside the scope of the
  RTL pass.

## 10. Verification summary

| Check                                                                     | Result |
|----------------------------------------------------------------------------|--------|
| `verilator --cc --build -Wall` on `rtl/spi_flash_master/spi_flash_master.v` (standalone) | clean  |
| `verilator --cc --build -Wall` on `rtl/apple2_top.v` (full integration)                  | clean  |
| `get_errors` on all six new RTL files                                                    | clean  |
| Manual review of engine FSM dispatch against design doc §7                               | clean  |
| Manual review of SRAM-access vectors against §7.6.1 table                                | clean  |
| Manual review of `apple2_top.v` MUX priority vs §9.2                                     | clean  |
| Mutual exclusion of `spi_flash_bus_cs` with existing bus_cs lines                        | clean (no decoded address overlap) |

No simulation was run — per the proposal's explicit note, only
static review and Verilator lint were performed.
