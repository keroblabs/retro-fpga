# Slot 5 Apple Mouse Card (USB HID)

## Architecture

The reference is the Apple C Emulator's
[mouse_spi.c](https://github.com/keroblabs/apple_c_emulator/blob/7db6245/core/emulator_core/mouse_spi.c)
and [mouse_src_spi.asm](https://github.com/keroblabs/apple_c_emulator/blob/7db6245/core/images/fw/mouse_driver/mouse_src_spi.asm).
The emulator's fictional slot-relative data/control registers and artificial
send/receive delays are replaced by the existing Slot 7 IOMEM single-byte
mailboxes. The RP2040 owns card state; **no new GPIO or CPU-visible registers**
are required. No changes to game controller/paddle mapping.

* USB HID boot mouse reports are delivered to the card once per report.
  Signed deltas are applied at 1:1 sensitivity, using signed intermediate
  arithmetic and clamping to independent 16-bit inclusive X/Y limits.
  Reversed bounds are normalized; default range 0–1023 for both axes.
* Left USB button is the Apple button; other buttons and wheel are ignored
  by the card, but remain available in existing diagnostics. Disconnect
  publishes a button release. Movement while disabled does not accumulate.
* Apple mode bits 0–3: enable, movement IRQ, button IRQ, VBL IRQ.
  Pending causes latch until SERVE or reset/mode change; READ returns
  position plus movement since last READ and current/previous button state.
* Controller reset/INIT resets mode, IRQ, position, bounds and BASIC input
  state. A CPU reset also releases the hardware IRQ and resets card state.
* VBL source is the real FPGA video blank signal. SPI selector 20 returns
  its rolling 8-bit rising-edge count. While VBL mode is enabled, the
  cooperative IOMEM owner samples this at 500 µs intervals when idle.
  Changes coalesce into one pending cause, even when servicing another
  command delays polling; the initial sample establishes a baseline.
* SPI selector 19 writes an active-high assertion request (01 = assert,
  00 = release); the SPI slave publishes the corresponding active-low
  CPU IRQ_N on the falling CPU phase. This is ANDed with the existing
  external active-low IRQ input at the CPU adapter. The bootstrap masks
  card IRQs, and both FPGA hard reset and CPU-only reset clear the level.
  SERVE clears the latched causes and synchronizes IRQ release **before**
  publishing the command ACK. No RP2040 DMA, IRQ pulse, or extra wiring.

## IOMEM protocol

All commands use $C0F1 (write when bit 7 clear), $C0F3 (read bit 7 ready),
$C0F2 (read/consume reply), regardless of the ROM's actual slot.
The command byte is $30 OR the reference command number. Send any listed
parameter bytes in order, waiting for TX consumption between bytes, then
consume the mandatory $60 ACK and the stated fixed-length response.
No parameters are treated as opcodes; calls must complete without nesting.

| Opcode | Apple call | Parameters | Payload bytes after ACK |
|---|---|---|---|
| $31 | CLAMP | minL,maxL,minH,maxH,axis (0=X,1=Y) | 0 |
| $32 | INIT | none | 0 |
| $33 | SERVE | none | 1: pending cause bits, cleared on service |
| $34 | READ | none | 5: XL,YL,XH,YH,status |
| $35 | CLEAR | none | 0 |
| $36 | POS | XL,YL,XH,YH | 4: clamped XL,YL,XH,YH |
| $37 | HOME | none | 0 |
| $38 | SET | mode | 0 |
| $39 | COUT | BASIC character (bit 0 controls enable) | 0 |
| $3A | CIN | none | 1: BASIC character, 00 between strings |

Status bits: $02 movement IRQ, $04 button IRQ, $08 VBL IRQ, $20 moved since
READ, $40 previous READ button, $80 current button. SERVE returns carry clear
if a mouse IRQ was present, carry set otherwise. READ does not clear IRQs.
All values are reference-compatible. BASIC uses a stable coordinate/button
string snapshot per character sequence.

The normal IOMEM 250 ms inter-byte timeout applies to parameters and replies.
The RP2040 remains the only SPI owner and uses no blocking wait. After the
last reply is consumed, a next command already pending is accepted on the
next idle poll, leaving a cooperative USB/Ethernet scheduling boundary.

## ROM and interrupt discipline

`rp2040/slot_roms/mouse_src.asm` retains the original Mouse ID bytes, public
jump table at $Cn12–$Cn19, screen-hole layout, and C800 expansion routines.
SERVE stays in the relocatable 256-byte slot page. It discovers its slot
using a temporary RTS at zero-page $45 (original byte restored with IRQs
masked), not the monitor RTS at $FF58. This is required when an application
such as MultiScribe installs an IRQ vector in language-card RAM and the
monitor ROM is not visible. Other calls mask
interrupts before entering expansion ROM, clear the CFFF latch, and restore
caller status in the slot page after returning. BASIC IN/OUT entry also
masks IRQs until it returns; its COUT stack balance is corrected from the
reference. The Clock Card now masks IRQs for both public entries. The
SD driver already protected all expansion calls; its boot entry now masks
before slot discovery. This prevents an interrupt to the Mouse Card from
changing the active expansion-ROM slot or reentering an IOMEM transaction.

The Slot 5 ROM is assembled by XA and packed into the unchanged boot stream,
with its expansion area at offset $800. Native USB builds default
`RP2040_ENABLE_MOUSE_ROM=ON`; set explicitly in an existing CMake cache.
The FPGA and RP2040 must be rebuilt/programmed together.

## Verification and bring-up

Native host build with all three cards:

```sh
cmake -S rp2040/tests -B rp2040/build/mouse-tests \
  -DRP2040_ENABLE_MOUSE_ROM=ON -DRP2040_ENABLE_CLOCK_ROM=ON \
  -DRP2040_ENABLE_SDCARD_ROM=ON
cmake --build rp2040/build/mouse-tests --parallel 4
ctest --test-dir rp2040/build/mouse-tests --output-on-failure
```

Add `-DRP2040_TEST_RTL=ON` for the Verilated SPI wire tests.
The system verification suite also contains `system.mouse_irq` (bootstrap
gating, IRQ assertion/release, partial/invalid frames, VBL counter, mailbox
invariance and reset).

Initial hardware qualification: boot ProDOS; confirm Mouse Card recognition
and tracking in Apple Desktop; test the corners and continuous relative
motion, left-button press/release/drag, disconnect/reconnect, and VBL mode.
While the mouse is moving, read the clock and exercise both SD images.
Verify subsequent gamepad and keyboard input are unchanged and warm CPU
reset releases the interrupt. Diagnostic state is visible through SWD at
`rp2040_firmware.iomem.mouse` and `rp2040_firmware.iomem.sent_mouse_irq`.

This branch includes native controller, transport and assembled-ROM tests;
physical FPGA and Apple Desktop qualification are still required.

### Diagnosing the MultiScribe interrupt freeze

The repository's MultiScribe executable sets mouse mode $0F (movement,
button and VBL IRQs) and invokes SERVE and READ from its own interrupt
handler. Stationary mouse input does not prevent VBL IRQs.

From the trusted-LAN Telnet console, run `mouse` before starting MultiScribe,
then twice, a few seconds apart, while it is frozen. The output reports:

- Current mode, pending cause bits, last SERVE result, and the last IRQ
  level sent to the FPGA (not a physical readback).
- Cumulative IRQ assert/release frame counts, VBL edges observed while
  enabled, and completed command counts since RP2040 startup.
- Current IOMEM command and phase (0=idle, 1=receive, 2=mouse parameters,
  3=wait free, 4=send, 5=wait consumed), and reply progress.

If VBL edges advance but SERVE does not, the CPU is not reaching that
mailbox command. If SERVE and READ advance continuously, the CPU is at
least entering the IRQ path. If desired, after capturing the baseline,
run `mouseirq off` to temporarily inhibit the mouse wire IRQ without
changing mode or discarding pending causes. Check `mouse` again to
confirm IRQ sent is 0. This is a diagnostic only: an application waiting
for interrupts may remain frozen even if the wire is released.
Use `mouseirq on` to restore normal delivery; CPU reset also restores it.
The console never communicates directly with SPI; the IOMEM scheduler
publishes level changes at transaction boundaries.

After the B-bit correction, the physical MultiScribe IRQ reached SERVE and
READ, but the CPU subsequently returned to $FA4F (an operand byte of a
monitor ROM JSR) and latched a nonzero-bank bus error. The second IRQ edge
overwrote the first trace. For a controlled reproduction, inhibit interrupts
before loading MultiScribe, then use `mouseirq once` instead of `mouseirq on`.
After the first SERVE while an IRQ is asserted, the transport releases IRQ
and inhibits subsequent assertions while preserving pending causes. Collect
`cpu` and `mouse` before resetting, even if MultiScribe continues running.
`mouseirq on` and `mouseirq off` cancel the one-shot setting; CPU reset
restores normal continuous operation. This is diagnostic only, not a change
to normal Mouse Card semantics.

The one-shot hardware capture confirmed exactly one IRQ assertion and one
release, one SERVE and one READ, and the same invalid RTI target. On entry
the CPU correctly saved $F514 and P=$A1 (B clear) at AUX stack addresses
$01FB-$01F9, then fetched $C3FA through the auxiliary language card. At
the failing return ALTZP was clear and RTI read P=$FF and PC=$FA4F at
main stack addresses $010B-$010D. The monitor's BRK path contains a JSR
whose stacked return address is $FA4F; that is a strong clue, not proof
that the ROM took that branch. The first 32 entries ended before the
ROM's stack status read. CPU debug protocol D2 extends this trace to
192 cycles while preserving the final 16 cycles, requiring matching
FPGA and RP2040 builds. A direct CPU regression also isolates the
ROM-style status discrimination sequence at SP=$01FB.

The extended D2 capture disproved the suspected BRK path: the ROM read
P=$21 at AUX $01F9, selected hardware IRQ, and constructed a synthetic
main-stack frame ($C3F4, P=$F4) at $01FC/$01FD and $01FB. It entered
ProDOS at $BFEB with SP=$FA, confirmed by the write of $FA to $BF8B at
$DF49. The installed ProDOS bytes in the repository hard-drive image
match the physical trace. Its stack guard at $DF64 uses TSX/BMI to skip
16 pulls for a high stack pointer, and its exit at $DFB6 uses LDX
$BF8B/BMI to skip 16 pushes. TSX microcode forced the ALU to 16-bit
width: SP=$01FA produced X=$FA but N=0, whereas LDX $BF8B produces
N=1. The asymmetric guard therefore explains the observed +16 stack
displacement to $0A, with RTI reading $010B-$010D instead of $01FB-$01FD.
Correct TSX microcode to select ALU width by X/E, not force 16-bit;
TSC remains 16-bit. The physical retest is still required.
