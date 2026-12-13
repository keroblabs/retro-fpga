# Dual-mode SPI DMA — Phase 6

Accepted pre-DMA source baseline: dcf1f92 (44/44 at both clocks).
This first change is deliberately isolated: no existing production module,
SPI selector decoding, or system test has been changed.

## Contract

All logic runs on the existing master clock. CPU bus halt is a handshake:
halt_request asks the CPU wrapper to finish its current transaction and
freeze execution; cpu_halted acknowledges this, and remains asserted until
halt_request is removed. The DMA engine grants ownership at a physical
falling phase only. It keeps requesting halt until ownership is retired.
The free-running VGA/SDRAM phase cadence and refresh are never stopped.

Two mutually exclusive owner selects drive the future apple_system muxes:

* dma_cpu_sel: inject dma_addr[15:0], dma_rw, dma_m1=0, dma_wdata and
  gated rise/fall enables at the core interface. Route the actual system
  response to DMA. Existing MMU, IOU, boot PROM and IOMEM perform their
  own decode and side effects.
* dma_memory_sel: inject the 24-bit logical address and request at the
  translated memory interface. Keep the CPU-side transaction enables
  inactive. Route the actual SDRAM/cache bridge response to DMA.

The owner select is not a transaction qualifier. dma_cycle identifies a
real armed/active transaction; deselect SDRAM on every idle DMA slot.
The engine arms on a real fall and drives its request before the next
physical rise. It waits for a valid completion and the fall before
retiring and incrementing. A missing completion at fall is fatal and
requires reset: never replay a possibly committed write. A lost CPU halt
acknowledgement is also fatal. The engine does not generate independent
clocks, fake memory-ready signals or synthetic completions.

SPI and paddle publication/timebase must be separated from transaction
enables during integration. IOMEM request capture/ack must still be
qualified by real CPU-mapped bus accesses, not idle DMA slots.

## Proposed SPI ABI (Phase 6A command-side contract)

| Decimal | Hex | Selector | Payload / response |
| ---: | --- | --- | --- |
| 9 | 09 | DMA_CONTROL | bit 0 halt request, bit 1 memory target (0 CPU), bit 2 auto increment, bit 3 W1C command error; bits 7:4 zero |
| 10 | 0A | DMA_ADDR_LO | address bits 7:0 |
| 11 | 0B | DMA_ADDR_HI | address bits 15:8 |
| 12 | 0C | DMA_ADDR_BANK | address bits 23:16 |
| 13 | 0D | DMA_WRITE | queue one byte |
| 14 | 0E | DMA_READ_REQUEST | queue one read, payload ignored |
| 15 | 0F | DMA_READ_DATA | return latched result; consume only after a valid committed frame that advertised a ready result |
| 16 | 10 | DMA_STATUS | return status snapshot, non-destructive |

Status bits: 0 grant, 1 busy, 2 read result ready, 3 sticky command
error, 4 memory target, 5 halt request, 6 increment, 7 fatal. A fatal
state retains grant and halt request, blocks commands, and requires reset.
Commands are serialized. Address/control mutation and new transfers
while busy or with unread result are rejected with sticky error.
Address registers may be written before halt, but transfers require
actual grant. CPU mode requires bank byte zero, direct mode permits
000000–10FFFF. Increment is 24-bit; next access outside the selected
aperture is rejected rather than silently wrapping into another bank.
Direct AUX15 writes are forbidden after boot; CPU mode retains existing
MMU rules. Direct protection is checked again before arming.

## Semantic SPI-to-DMA interface

The SPI slave owns selector numbers and transport staging registers.
The DMA engine knows only these semantic signals, never SPI selector
numbers, SCLK, CS, framing or bit counts.

| SPI -> DMA value | Commit strobe |
| --- | --- |
| dma_addr_l | addr_l_wr |
| dma_addr_h | addr_h_wr |
| dma_addr_bank | addr_bank_wr |
| control | control_wr |
| data_in | write_req |
| — | read_req |
| — | read_ack (only a previously advertised result) |

DMA -> SPI: data_out (latched read result), status (live status byte).
The SPI slave stages values at the existing thirteenth-edge commit,
asserts the corresponding single-cycle strobe and defaults all strobes
low on subsequent master edges. Values and strobes are in the same
master-clock domain. The DMA engine accepts only idle/legal register
writes and owns the live address counter, latched request and result;
this avoids stale SPI staging bytes resetting auto-increment or rejected
commands changing active transactions. No feedback address register is
required: each address byte is changed only by its own accepted strobe.
The transport must provide mutually exclusive strobes.

At integration, extend the fifth-edge transmit selection for 15/16
and the existing thirteenth-edge commit cases for 9–15; add port,
reset/default assignments and a read-result advertisement latch.
Selector 15 is acknowledged only if ready was advertised at decode
and the complete frame commits. Selector 16 is a non-destructive
snapshot. An aborted or overlong frame cannot consume/replay a result.
Preserve first five status bits and all selectors 0–8.

Phase 6A tests drive the semantic interface directly; no SPI selector
numbers are used by the standalone DMA engine or its test harness.

## Verification stages

6A (this commit): standalone RTL engine through public pins, two actual
clock ratios (96/48 master ticks per CPU period). Six cases: ownership,
transfers (all byte values, every bank), increment, interlocks, protection,
recovery. The completion stimulus is a test model, not a real MMU/bridge.
This is not acceptance of actual SPI framing, memory side effects or
hardware CPU stop semantics.

6B: extend SPI framing and wire the two localized muxes into apple_system.
Test commands via real SPI pins, DMA against the same independent MMU/IOU
and memory oracles, and all previous 44 tests. Existing reserved-selector
tests must distinguish the intentionally newly assigned DMA selectors;
do not simply remove their framing coverage.

6C: integrate the actual apple_vga_memory bridge, verify cache coherence,
video/refresh and real timing, then qualify hardware CPU halt/resume.
Tray hardware regression via RP2040 USB CDC structured commands follows
after physical SPI bring-up. No host-side simulation of Apple logic.

## Run 6A

From apple_system:

```sh
unset VERILATOR_BIN
systemd-run --user --scope -p MemoryMax=2G -p TasksMax=64 \
    bash verification/run_phase6a.sh
```

Use --phase6a-only to execute just the six new tests. Full regression
expected 50/50 per clock. First execution pending devel.
