# Apple system control plane (FPGA port, initial source drop)

Derived from the proven `../../rtl_single` MAX II design at `2d64b72fbf6e08c66d52eb5eb9c98c57ded253d2`.
This folder is a separate implementation; do not link it together with
legacy CPLD modules. The existing CPLD and apple_vga_memory sources remain unchanged.

## Interface

`apple_system` is the CPU-side MMU/IOU, local-read mux, boot overlay, IOMEM,
SPI mailbox, paddle and Apple switch logic. It contains neither CPU RTL nor
SDRAM/video RTL. Connect its `cpu_addr`, `cpu_rw`, `cpu_m1`, `cpu_wdata`,
`cpu_sdram_n`, `cpu_rdata`, `cpu_rdata_valid`, `cpu_done`, video controls,
`v_blanking`, `cpu_ready`, `cpu_rise_ce`, `cpu_fall_ce` directly to the
like-named apple_vga_memory ports. Use the same master `clk` and active-low
reset. CPU core address/RW/M1/write data must be stable before rise and
through fall; changes after fall are for the next cycle. Sample retained
`core_rdata` when valid; `core_done` is a one-clock completion pulse.
The CPU must stay reset until memory is ready; the phase in which ready
first asserts must be a benign read, with the first owned cycle starting
at the next rise enable. The first integration must
verify startup alignment and CPU data/phase timing. No new divider, PH3,
DMA gate, desktop selection, expansion strobes or bidirectional CPU data bus.
Internal slot selection remains because onboard slot ROMs still require it.

## Memory allocation

| Logical backing address | Purpose |
|---|---|
| 000000–00FFFF | MAIN |
| 010000–01FFFF | AUX0 |
| 020000–10FFFF | AUX1–15 (linear) |
| 110000–11FFFF | Protected Apple and slot ROM storage |

MAIN plus 16 AUX banks is 17 × 64 KiB = 1088 KiB; A20 is required.
A23:21 are zero; the bridge still owns physical MAIN/AUX0 interleaving.
C073 captures bits 3:0, upper bits ignored. MAIN always selects bank 0.
RAMRD/RAMWR/ALTZP/80STORE and language card priorities follow the CPLD.
Raw PAGE2 is read back in status, effective video PAGE2 is masked by 80STORE.
DHIRES width follows the old C observer: 80COL and (not HIRES or not AN3).
Colour is enabled in this initial port; no new monochrome register is assumed.
C019 exposes VBLBAR (the inverse of the VGA block's active-high v_blanking).

### Bootstrap compatibility

The existing 64-byte Stage 0 is copied, unchanged except for module name.
Stage 1 currently writes C073=6 to load ROM; to preserve the firmware, AUX6
temporarily selects backing bank 17 only during boot. C046 ends the overlay
and remap; thereafter all sixteen AUX banks are independent, including AUX6,
and ordinary RAM writes cannot reach bank 17. Existing slot ROM offsets
are unchanged. Stage 1 firmware and controller stream are not modified.
This boot compatibility decision must be exercised in the new system tests.

## Timing changes

All sequential logic is master-clocked. CPU soft switches, language card,
slot ownership and C073 commit at cpu_fall_ce. Address translation is
combinational before the bridge's rising phase capture. Local I/O read data
and mailbox write payload are captured at cpu_rise_ce. SPI retains the
existing synchronized external pins and toggle handshake; CPU publication
uses fall enable. Paddle timing uses 13 CPU cycles per count for both
supported master clocks (96 or 48 master clocks per CPU period).
No physical read-hold tail is needed with split internal data signals.
Unclaimed reads currently return zero, matching the CPLD's simplified local
status convention; authentic floating bus and exact CPU integration are
not claimed. Existing C070/C073 paddle trigger behaviour is retained.

## First build

From this directory:

```sh
VERILATOR_BIN="$HOME/Tools/verilator/bin/verilator" bash build.sh
```

This performs lint on both master clock configurations. This initial source
drop is **not yet accepted**: the existing CPLD regression results do not
automatically certify the new clock enables or address mapping. Next:
isolated CPU-bus tests for MMU/LC, C073, slot ROM, boot handoff, soft switches,
SPI/IOMEM, keyboard and paddles; then combine the two macroblocks with the
real CPU. Do not modify the independently verified video subsystem to
compensate for system-side defects.
