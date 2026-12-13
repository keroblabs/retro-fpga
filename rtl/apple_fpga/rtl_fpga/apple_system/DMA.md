# Dual-mode SPI DMA — Phase 6

Accepted pre-DMA baseline: dcf1f92 (44/44 at both clocks).
Phase 6A RTL approved for verification by owner. The standalone suite
now targets the staged register interface. Existing apple_system, SPI,
MMU, IOU and VGA/memory RTL are unchanged.

## Ownership and bus contract

All logic runs on the existing master clock. halt_request asks the CPU
wrapper to finish its current transaction and freeze execution; cpu_halted
acknowledges this and remains asserted until halt_request is removed.
Grant is acquired/released at a physical falling phase. The halt request
is retained until the grant is retired. The free-running VGA/SDRAM phase
cadence and refresh are never stopped.

Two mutually exclusive owner selects drive the future apple_system muxes:

* dma_cpu_sel: inject dma_addr[15:0], dma_rw, dma_m1=0, dma_wdata and
  transaction rise/fall enables at the core interface. Route the actual
  system response to DMA. Existing MMU, IOU, boot PROM and IOMEM perform
  their own decode and side effects.
* dma_memory_sel: inject the 24-bit logical address and request at the
  translated memory interface. Keep CPU-side transaction enables inactive.
  Route the actual SDRAM/cache bridge response to DMA.

The owner select is not a transaction qualifier. dma_cycle identifies a
real armed/active transaction; deselect SDRAM on every idle DMA slot.
Arm at a physical fall, drive request pins before the next rise, and wait
for valid completion and fall before retiring. The response belongs to
the active transaction only. A missing completion at fall or lost CPU
halt acknowledgement is fatal: retain halt and grant, require reset,
and never replay a possibly committed write. No invented clocks,
synthetic ready or completions.

SPI and paddle publication/timebase must be separated from transaction
enables during integration. IOMEM request capture/ack must still be
qualified by real CPU-mapped bus accesses, not idle DMA slots.

## Staged register interface (8 ports, 57 bits)

| Transport -> DMA | Width | Meaning |
| --- | ---: | --- |
| dma_addr_l | 8 | staged address bits 7:0 |
| dma_addr_h | 8 | staged address bits 15:8 |
| dma_addr_bank | 8 | staged address bits 23:16 |
| data_in | 8 | staged write byte |
| control | 8 | command/control byte |
| control_wr | 1 | one master-clock strobe per committed control write |

DMA -> transport: data_out (8-bit latched read result) and status
(8-bit live status). No other strobes or read acknowledgement. The
transport owns all selector decoding and staging registers. Only a
control_wr pulse makes the DMA engine sample a command. Repeated
identical control values execute again on distinct strobes; no
write-one/write-zero sequence is needed. Changing staged address/data
during a transfer cannot mutate the latched transaction.

## SPI ABI

| Decimal | Hex | Selector | Direction / meaning |
| ---: | --- | --- | --- |
| 9 | 09 | DMA_CONTROL | write control and pulse control_wr |
| 10 | 0A | DMA_ADDR_LO | write staged low byte |
| 11 | 0B | DMA_ADDR_HI | write staged high byte |
| 12 | 0C | DMA_ADDR_BANK | write staged bank byte |
| 13 | 0D | DMA_DATA_IN | write staged data |
| 14 | 0E | reserved | no action |
| 15 | 0F | DMA_DATA_OUT | non-destructive read |
| 16 | 10 | DMA_STATUS | non-destructive read |

CONTROL:

| Bit | Name | Meaning |
| ---: | --- | --- |
| 0 | HALT | request CPU halt |
| 1 | MODE | 0 CPU mapped, 1 direct logical memory |
| 2 | INC | transfer uses previous successful address + 1; 0 loads staged address |
| 3 | CLR | clear sticky command error on accepted command |
| 4 | READ | execute one read |
| 5 | WRITE | execute one write |
| 6–7 | reserved | must be zero |

STATUS:

| Bit | Name | Meaning |
| ---: | --- | --- |
| 0 | GRANT | bus granted |
| 1 | BUSY | queued/armed/active/fatal |
| 2 | READ_DONE | last accepted transfer completed as a read |
| 3 | ERROR | sticky command error |
| 4 | MODE | current target |
| 5 | HALT_REQ | requested halt |
| 6 | WRITE_DONE | last accepted transfer completed as a write |
| 7 | FAULT | fatal, reset required |

## Workflow and validation

1. Write control-only HALT/MODE (01 CPU, 03 direct). Poll GRANT and
   verify mode. Changing target while halted is another control-only
   write; wait until the previous transfer has retired.
2. Stage all three address bytes and, for writes, DATA_IN.
3. Commit READ or WRITE with HALT set and matching established mode.
   With INC=0 the engine snapshots the staged address. With INC=1 it
   uses the last successfully completed address plus one; staged address
   is ignored, staged write data is still captured. READ and WRITE are
   mutually exclusive. No execution before a grant, no implicit grant
   or target switch with an access command.
4. Poll STATUS for ERROR/FAULT, BUSY clear and the requested DONE bit.
   READ_DONE and WRITE_DONE clear together on acceptance of a new
   transfer and latch only after completion and physical fall.
   Rejected commands set ERROR without changing the last result,
   address, target or completion flags. Check ERROR before trusting
   DONE. A rejected command cannot clear ERROR even if CLR is set.
5. After READ_DONE, read DATA_OUT as often as necessary; it is not
   consumed and does not require acknowledgement. The next accepted
   read replaces it on completion. Control-only commands leave DONE
   flags/data unchanged. Reset clears everything.
6. Resume with control 00 and wait for GRANT to clear.

A continuation is valid only after a successful transfer in the same
mode within the same halt session. Reset, resume, mode change or
accepting an in-flight transfer invalidates it; successful completion
revalidates it. Rejected commands leave it unchanged. CPU mode accepts
000000–00FFFF; direct mode accepts 000000–10FFFF. A widened candidate
address is validated before capture, so increment never silently wraps.
Direct AUX15 writes are blocked after boot; CPU mode retains existing
MMU rules. Protection is also rechecked before arming. If that late
check fails the command errors with no DONE, no bus cycle and no valid
continuation (the accepted transaction never completed).

Example: halt direct 03, stage 000400 and C1, commit 23, poll WRITE_DONE;
stage D0, commit 27, poll WRITE_DONE (address 000401); commit 13 to
read staged address 000400 again, poll READ_DONE and read DATA_OUT.
For a repeated read using the previous address + 1, commit 17.
No extra control-clear transactions.

## SPI integration boundary (6B)

Extend fifth-edge transmit selection for 15/16, and the existing
thirteenth-edge commit cases for 9–13 only. Add ports, reset
initialization and default-low control_wr. No read acknowledgement
latch is needed. DATA_OUT and STATUS have no read side effects.
Preserve first five legacy status bits and selectors 0–8. An aborted
frame must not change staging or trigger a command; overlong frames
must not replay it. Selector 14 remains reserved.

## Verification plan

6A: eight standalone test cases exercise the staged register interface
with a continuously advancing 96/48 master-tick CPU period. The public
bus response stimulus is independent of the engine, not an MMU/SDRAM
implementation. See verification/README.md for coverage.

6B: wire the two localized muxes and extend real SPI framing. Verify
DMA through SPI against independent MMU/IOU/memory oracles and retain
all 44 original cases. Reserved-selector tests must distinguish newly
assigned selectors without dropping framing coverage.

6C: integrate actual apple_vga_memory, check cache coherence, video,
refresh and timing, qualify hardware CPU halt/resume. Physical Tray
verification via RP2040 USB CDC follows hardware SPI bring-up.

Run from apple_system:

```sh
unset VERILATOR_BIN
systemd-run --user --scope -p MemoryMax=2G -p TasksMax=64 \
    bash verification/run_phase6a.sh
```

Use --phase6a-only for only the eight DMA cases. Full regression: owner
confirmed 52/52 at both 100.7 MHz and 50.35 MHz on 2026-12-13.
Phase 6A accepted. Tested commit: `98f33cb53dcbf1c78d8e133dfcf6cc26f871381f`.
The approved DMA RTL is unchanged from 1344a73.


## Phase 6B — accepted SPI and bus mux integration

The accepted DMA engine is unchanged. apple_system_spi now owns the five
staged byte registers and the one-cycle CONTROL strobe. Selector 15/16
capture non-destructive response bytes on the fifth selector edge.
Only the existing thirteenth-edge commit writes staged registers;
selector 14 remains reserved. Legacy five status bits are unchanged.

apple_system adds core_halt_request (output) and core_halted (input).
The CPU wrapper must acknowledge only after its last real falling-edge
transaction has retired; hold acknowledgement until request drops.
While acknowledged but not yet granted, the CPU-side bus is idle.
Mux 1 selects CPU or CPU-mapped DMA address, direction, instruction
flag, write data and transaction enables. Mux 2 selects translated or
direct-memory DMA requests. Both idle DMA paths deselect SDRAM.
CPU responses are suppressed while halted/granted; DMA sees only the
selected response path. Real ready and physical phases remain
unchanged. No changes to MMU, IOU, IOMEM, paddle or memory RTL.

SPI captures mailbox requests only at a selected system rise, but
publishes on the ready-qualified physical fall. The paddle comparator
uses the physical rise and its trigger is masked when there is no
CPU-side owner. Thus time and controller publication continue while
DMA owns either path, without phantom I/O accesses.

Owner approved the Phase 6B RTL. Eight integration cases now drive real
SPI pins and both DMA paths with independent reference models. The
Phase 3 all-selector test preserves legacy mailbox assertions while
recognizing the new selectors. Run verification/run_phase6b.sh for
60 cases per clock (or --phase6b-only). Owner confirmed 60/60 at both
100.7 MHz and 50.35 MHz on 2026-12-13 (120/120 executions).
Phase 6B accepted. Tested commit: `a591698fa2a3d860d165cfdbe70bc703e165b497`.
The owner corrected C++ syntax in 27f6334; a591698 corrected ownership
assertions to require retention of completion flags and read data across
halt/resume. Both corrections were verification-only; production RTL
remains unchanged from the approved integration commit 0ea0562.
Hardware CPU halt and actual SDRAM/cache remain Phase 6C.
