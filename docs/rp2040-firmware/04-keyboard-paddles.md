# 04 — Hobbytronics keyboard and paddles

## 1. Keyboard architecture

Use the owner's Hobbytronics USB host board with its Keyboard-to-ASCII software, not TinyUSB on RP2040. The host board handles USB device enumeration, HID report decoding, modifiers and character generation. Physical USB keyboard plugs into that host. RP2040 only receives asynchronous TTL UART bytes, normalizes ASCII and forwards them to FPGA keyboard mailbox. This preserves the clean separation between peripheral and FPGA.

### Confirm the physical interface before enabling pins

The exact Hobbytronics revision, installed keyboard firmware, serial direction labels and settings are not yet established from the repo. Historical vendor material referenced by users describes keyboard ASCII serial at default 9600 baud; source: [Hobbytronics keyboard software page (historical)](https://www.hobbytronics.co.uk/usb-host-keyboard), [serial example and control-key observations](https://forum.arduino.cc/t/usb-to-ascii-using-hobbytronics-usb-host-board/654363), [default-baud discussion](https://forum.arduino.cc/t/read-ascii-characters-via-i2c-until-enter-pressed/613445). These are leads, not proof of the owner's installed unit. Confirm with markings, the correct vendor manual/firmware and a logic analyzer. If UART settings differ, update board config/test evidence rather than reflash the Hobbytronics board.

| Signal | Proposed connection |
| --- | --- |
| Hobbytronics serial output (verify TX label/direction) | RP2040 GPIO29 UART0 RX (J2_IO15) |
| Ground | Common RP2040/host ground |
| RP2040 GPIO28 UART0 TX (J2_IO16) | Leave unconnected/input initially; optional separately qualified host configuration/debug TX |
| Hobbytronics USB-A VBUS | Correct protected 5 V USB supply for host/keyboard arrangement |

GPIO28/29 are the existing firmware UART convention in [RP2040 interface](../hardware/qmtech-cyclone-v/rp2040-interface.md); they are also routed to FPGA. This is a proposed serial pair, not a verified physical wiring assignment. Confirm accessible connection points and that fitted FPGA leaves those signals tri-stated; if owner has already chosen different pins, use the confirmed wires and valid RP2040 UART mux. Never connect two outputs together. Check serial output swing (3.3 V compatible required) and idle level before connecting; a 5 V TTL output requires appropriate level conversion. Do not connect USB D+/D− to UART pins. Do not power any signal from 5 V. Owner confirmed 3.3 V host-board supply and USB 5 V on bench, but actual loaded VBUS, regulator/current limit, reverse-current protection, correct USB-A power path and no backfeed still require confirmation. J4 mini-USB on RP2040 has unconnected VBUS/ID per [USB host power](../hardware/qmtech-cyclone-v/usb-host-power.md); that document describes a future native RP2040 USB-host path, not this external host's UART interface. No native USB host stack in current firmware. Do not attach a powered PC USB line to a separately supplied VBUS.

Starting UART config: 9600 baud, 8 data bits, no parity, 1 stop bit, idle high, no flow control (provisional until observed). Link hardware_uart on target. RX only, no stdio on keyboard UART. Before the combined boot, use a scope or analyzer to measure start/stop bit width (~104 us at 9600), amplitude and decoded bytes for A, a, 1, space, RETURN and BACKSPACE. First record host's actual key sequences. If host sends I2C rather than UART or installed firmware is not keyboard-specific, stop for owner confirmation. Do not assume serial hardware behavior based on a different product.

## 2. Keyboard software

Keep UART RX adapter separate from portable ASCII mapping and mailbox delivery. Use nonblocking uart_is_readable()/uart_getc or an RX interrupt feeding a bounded ring. At 9600 8N1 a byte arrives about every 1.04 ms; a 250 kHz SPI frame is much shorter. Drain RX each cooperative loop; do not wait in command processing, do not print on RX path. RX interrupt, if used, only captures bytes and overrun errors; no SPI or IOMEM calls from interrupt. One owner of ring or explicit single-producer/single-consumer discipline. Proposed 64-byte ring; record high-water mark, overflow and UART errors. Drop newest on full with visible counter; never corrupt previously queued chars. No implicit auto-type or replay from the board. Flush buffered keyboard input when new boot starts and before enabling forwarding at download completion.

Initial mapping policy (confirm actual module sequences):
- ASCII letters: map a–z to A–Z for predictable Applesoft command entry during this phase; preserve digits and punctuation including colon, parentheses, quotes, plus, minus, comma and spaces. Shift/caps behavior for ordinary ASCII already handled by host. Preserve existing uppercase; general lowercase support can be enabled in later mode.
- CR 0x0D = RETURN; normalize lone LF 0x0A to CR and collapse a confirmed CR-LF pair into one RETURN.
- BS 0x08 and DEL 0x7F map to BS for left/backspace handling; verify in BASIC.
- Ctrl-C 0x03 and ESC 0x1B are useful, but special host multibyte modifier/function-key sequences must be confirmed before enabling. Ignore unsupported control sequences, NUL and high-bit/non-ASCII data rather than forwarding arbitrary junk. In particular a historical user observed NUL prefix for Ctrl key combinations; do not assume every board firmware emits that prefix. Verify ordinary command typing first, then handle confirmed prefixes with bounded parser state/timeout, discarding the full unsupported sequence instead of leaking suffix into BASIC. No mapping for reset, mouse or buttons.
- Pass only seven-bit key payload to FPGA. Never set Apple D7 explicitly in UART mapping.

On each scheduler pass: while keyboard forwarding enabled, poll selector 5; if flag bit 2 clear and data queued, send selector 2 with current byte; wait until flag 2 clears before advancing to next. Observe the pre-frame status and use one SPI owner. Do not drop or resend a byte after a successful frame; pending can remain until Apple reads and clears strobe. The current RTL supplies D7=1 on key pending at the CPU keyboard read, D6..0 the payload, and retains last character after strobe clear. Apple's own ROM handles clear via qualified write in $C01x. It is not RP2040's responsibility to clear D7, manufacture memory reads, or route UART directly to CPU. Test back-to-back input, held key/repeat, backspace, return, overflow, and disconnection without deadlock. Keyboard provider is independent of IOMEM response mailbox and boot takes transport priority.

## 3. Paddle register initialization

The board must begin with known virtual analog values, not use the FPGA reset defaults (128,200,70,90 in current RTL). No physical analog input is required. For each new coordinated boot, send these exact selector/data pairs before responding to the boot request:

| Paddle | Selector decimal | Data decimal | Hex data | Apple sense address |
| --- | ---: | ---: | --- | --- |
| PDL0 | 3 | 128 | 80 | $C064 |
| PDL1 | 4 | 128 | 80 | $C065 |
| PDL2 | 6 | 200 | C8 | $C066 |
| PDL3 | 7 | 100 | 64 | $C067 |

Set selector 8 data 00 (no buttons pressed). No writes to selector 5 except status polls. The controller need not continuously refresh these values; FPGA publishes staged values on CPU falling enable, then snapshots them at paddle trigger ($C070 qualifies a measurement). Trigger/pulse duration and sense bit 7 are RTL-owned; no software delay loop on RP2040 and no IOMEM paddle opcode. There is no SPI read-back of raw paddle values, so test with actual CPU sense/timing and BASIC. Test high/low pulse duration, relative ordering, zero/255 edge cases and update-during-measurement behavior in simulation; fixed production settings must remain exactly as specified.

[apple_system_paddle.v](../../rtl/apple_fpga/rtl_fpga/apple_system/apple_system_paddle.v) divides by 13 CPU periods per count (96 or 48 master clocks per CPU period). With ~1.049 MHz CPU rate this is ~12.39 us/count; expected nominal times for raw 128/128/200/100 are ~1.59/1.59/2.48/1.24 ms (edge/trigger quantization applies). Full charge cycle advances through 255 before accepting a new trigger. Spacing between BASIC tests should allow the prior cycle to finish.

**PDL() is a measurement, not a direct register read.** The bundled Apple ROM at $FB1E starts measurement then loops on $C064 indexed by paddle number. For a high sense bit, the repeated LDA absolute,X/BPL-not-taken/INY/BNE-taken path is nominally 11 CPU cycles; FPGA timer advances every 13. Initial approximation raw * 13/11 suggests PDL(0) and PDL(1) ~151, PDL(2) ~236, PDL(3) ~118, subject to trigger/loop phases and real CPU clock/behavior. These are engineering estimates, not pass/fail golden numbers. Confirm by exercising actual Applesoft ROM and actual hardware CPU simulation with production firmware; capture exact expected counts for each profile. If values differ from desired raw settings, do not silently recalibrate firmware or alter the RTL timer. First establish reproducible agreement between simulation and physical behavior; discuss calibration separately if needed. Reference for PREAD: [Inside the Apple IIe, monitor subroutine table](https://vintageapple.org/apple_ii/pdf/Inside_The_Apple_IIe_1985.pdf#page=86).

## 4. Manual owner acceptance

With no slot ROMs or disk attached, expect Apple ROM to launch Applesoft BASIC and show an interactive prompt. Let the actual ROM execute; do not inject BASIC prompt or command results from the RP2040. If it lands in monitor or remains in slot scanning, record the displayed screen/CPU path and investigate no-slot startup in simulation rather than introducing an HDD, changing vectors or forcing a jump. A normal documented manual ROM command to enter BASIC may be evaluated if owner agrees, but automatic BASIC prompt is the planned goal.

Marcio types each line separately on the physical keyboard, presses RETURN, reads/captures VGA output:

    PRINT 2+3
    PRINT PDL(0)
    PRINT PDL(1)
    PRINT PDL(2)
    PRINT PDL(3)

Arithmetic must return 5. All paddle readings must be numeric 0–255 and match the simulated reference of the same image and clock profile within an explained quantization tolerance; repeat readings (separate lines) and record actuals. PDL0 and PDL1 should agree, PDL2 highest, PDL3 lowest. The acceptance record must include raw settings and actual BASIC results without falsely claiming direct equality. Test editing a line using BACKSPACE and RETURN before final readings. No hard-coded response values are permitted.
