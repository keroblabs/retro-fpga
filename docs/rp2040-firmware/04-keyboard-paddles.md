# 04 — Hobbytronics keyboard and paddles

## Native USB input

The following is the current integrated USB behavior. The UART sections
below are retained as the legacy bring-up reference; Hobbytronics RX is
disabled by default. USB starts only when the initial ROM download is complete,
so enumeration cannot interfere with the boot mailbox timeout. The existing
boot-HID polling path handles one keyboard interface and one mouse interface,
typically on a composite receiver. New presses, not repeated identical HID
reports, generate keys. A held ordinary key repeats after 500 ms, every 75 ms;
release or disconnect stops repeat. Only seven-bit characters are queued.
Caps Lock starts on; software toggles it per key-down (no LED output report).
Shift affects letters and punctuation; the selected layout is US/Apple ANSI.

| PC key | Apple payload |
| --- | --- |
| Enter | 0D |
| Esc | 1B |
| Backspace / Left | 08 |
| Right | 15 |
| Down / Up | 0A / 0B |
| Tab | 09 |
| Delete | 7F |
| Ctrl+A..Z | 01..1A |

Unmapped keys are ignored. Ctrl+Space and Ctrl+@ can send NUL. Win
combinations are consumed locally. Left/right Alt independently contribute
to the two Apple button states, OR'ed with the mouse buttons.

| Control | Result |
| --- | --- |
| Win+P | Paddle mode; recenter to 128/128, even if already selected |
| Win+J | Joystick mode; recenter |
| Win+R | CPU reset (no ROM reload) |
| Win+Left Alt+R | Apple cold start via SW0 plus CPU reset |
| Mouse left / Left Alt | SW0 / Open Apple |
| Mouse right / Right Alt | SW1 / Closed Apple |

Paddle mode accumulates signed mouse X/Y deltas, clamping each raw input
to 0–255. Joystick mode uses clamp(128 + delta × 12), not accumulation;
zero deltas center the relevant axes. A 50 ms no-report timeout returns
both axes to 128 even when the mouse emits no stationary reports.
Disconnect clears the mouse/keyboard buttons and centers the joystick
(paddle positions are retained). PDL2 and PDL3 keep their boot values.
The service coalesces changed input values and sends them through its
single SPI scheduler, between idle IOMEM polls, with fair rotation between
keyboard, paddles and buttons. Key delivery remains protected by pending bit 2.
A physical AKD level update (selector 18) takes priority over queued keys and
paddles/buttons after an idle poll, without waiting for the key mailbox.
Mapped held keys contribute to AKD independently of repeat; modifiers alone,
Caps Lock, unsupported keys and host shortcuts do not. Disconnection clears
AKD. The legacy character-only UART cannot report physical key transitions,
so UART input alone does not assert AKD.

Hardware acceptance, using the matching new RTL and firmware:
1. Boot with the keyboard/mouse receiver connected (and test connection
   after boot). Verify BASIC/ProDOS, type `PRINT 2+3`, punctuation, arrow keys,
   Escape, and Ctrl-C. Try Caps Lock, either Shift, and held-key repeat.
   Run `10 PRINT PEEK(49168):GOTO 10`: an up arrow should report 139
   while held and 11 on release; a down arrow should report 138 then 10.
   Verify Copy II Plus menu navigation stops when the arrow key is released.
2. In BASIC, read `PDL(0)` and `PDL(1)` (timing-derived, not direct raw
   register values). Move along both axes in paddle mode; verify bounds
   and persistent positions; Win+P should restore the center.
3. Win+J: move and stop; verify output returns to center. Observe raw
   `rp2040_firmware.hid.paddle` over SWD if BASIC samples too slowly.
4. Check `PEEK(49249)` and `PEEK(49250)` bit 7 for left and right buttons,
   including simultaneous mouse/Alt presses and independent release.
5. With no disk write active, test Win+R and then Win+AltL+R; neither should
   trigger the FPGA bootstrap prompt. Verify the cold-start path and retained
   ROM, and exercise the normal FPGA hard-reset workflow separately.
   Do not reset during active disk writes.

Native host tests cover the key translation, queue, repeat, mouse modes,
button OR, reset dispatch and existing boot/mailbox regressions.
The RTL bootstrap-map bench now covers the local reset pulse, preserved
button, cleared keyboard and reset vector mapping. Hardware behavior
still requires the matching FPGA build and physical acceptance.


## 1. Keyboard architecture

Use the owner's Hobbytronics USB host board with its Keyboard-to-ASCII software, not TinyUSB on RP2040. The host board handles USB device enumeration, HID report decoding, modifiers and character generation. Physical USB keyboard plugs into that host. RP2040 only receives asynchronous TTL UART bytes, normalizes ASCII and forwards them to FPGA keyboard mailbox. This preserves the clean separation between peripheral and FPGA.

### Confirm the physical interface before enabling pins

The owner verified that his Hobbytronics board sends ASCII at 9600 baud and selected GPIO18 for RP2040 receive. The earlier opt-in firmware used UART0 RX on GPIO29; the default firmware did not enable serial reception. Neither could receive on GPIO18. The RP2040 mux maps GPIO18 to UART0 CTS, so the new build uses a receive-only PIO UART.

| Signal | Connection |
| --- | --- |
| Hobbytronics serial output (TX) | RP2040 GPIO18, daughterboard J1 TDO, RX only |
| Ground | Common RP2040/host ground |
| RP2040 GPIO17 | Not used; leave unconnected |
| Hobbytronics USB-A VBUS | Correct protected 5 V USB supply for host/keyboard arrangement |

GPIO18 is TDO on the [daughterboard J1 header](../hardware/qmtech-cyclone-v/rp2040-interface.md), not on the Cyclone V core's independent JTAG header. With power off, verify which header is wired and isolate daughterboard J1 from any JTAG cable that also drives GPIO18. RP2040 programming still uses JP4 SWD. Never connect two outputs together. Check that the serial output at GPIO18 is 3.3 V-compatible and idle high; a 5 V output needs level conversion. USB VBUS supplies the Hobbytronics keyboard port, not the serial pin; see the [USB power notes](../hardware/qmtech-cyclone-v/usb-host-power.md).

The receiver expects 9600 baud, 8 data bits, no parity, one stop bit, idle high, and no flow control. After wiring qualification, use [the keyboard-enabled ELF](../../rp2040/README.md#keyboard-and-physical-bring-up-tray). At GPIO18 expect about 104 µs per bit and ordinary ASCII.

**Legacy pair confirmed on Tray (2026-12-17):** the previous `tray-gpio18` bundle worked with the old bitstream and manual KEY1. **Do not use that ELF with the new GPIO3-reset bitstream.** Its LED can blink while GPIO3 remains pulled low. Pressing or releasing the manual button cannot override another asserted reset input.

### Load the matching GPIO3 reset firmware

For normal SRAM testing, use the [GPIO18-enabled build](../rp2040-workflow.md#3-repository-and-build) and [standalone Tray load](../rp2040-workflow.md#6-download-to-tray-and-execute-normal-cycle). With the matching FPGA bitstream already loaded, leave KEY1 released. The firmware itself controls reset. **No bundle or probe is required.** A headless ELF can also reach the BASIC prompt but does not listen on GPIO18.

#### Optional recovery bundle

The bundle copies the compiled ELF byte for byte and packages it with a loader, checksum manifest, and read-only probe for that exact ELF. It does not patch the binary or add startup behavior. Use it to rule out stale copies or diagnose a failed boot.

For this Tray test, the FPGA image is from `devel-rtl:/home/marcio/rtl-build/src/cyclonev.DMTWVNZ6/artifacts` (RBF SHA-256 starts with `66e42450c6622c7f`), and the reset-capable ELF SHA-256 starts with `e91d6d0a3d550e75`. An FPGA rebuild with the identical RBF hash is equivalent. The legacy ELF from devel's `tray-gpio18` bundle starts with `c65d632c1b1e75e9` and cannot release GPIO3.

The recovery bundle for this test is already prepared on devel. If a probe is needed for a later build, generate a new bundle from that unstripped ELF, using a fresh destination:

```sh
python3 rp2040/tools/prepare_keyboard_probe.py rp2040/build/auto-reset-2mhz/rp2040_bringup.elf \
    --gdb "$HOME/Tools/gcc_toolchain_arm/bin/arm-none-eabi-gdb" \
    --tray-dir rp2040/build/auto-reset-2mhz/tray-auto-reset-next
```

On Tray, copy the **prepared recovery bundle** into a fresh directory and verify all files. The loader must print the expected ELF hash above for this test:

```sh
mkdir -p "$HOME/Tools/fpga" &&
    run=$(mktemp -d "$HOME/Tools/fpga/auto-reset-test.XXXXXX") &&
    bundle=tray-auto-reset-2mhz-recovery &&
    scp -r "marcio@devel:/home/marcio/Projects/emulators/retro-fpga/rp2040/build/auto-reset-2mhz/$bundle" "$run/" &&
    cd "$run/$bundle" && sha256sum -c SHA256SUMS
```

With the matching FPGA bitstream already loaded and KEY1 **released**, use only the SRAM loader. Do not reload if the correct ELF was already verified and the goal is to preserve the failed boot state for the probe below. Do not power-cycle after a successful SRAM load.

```sh
bash program-rp2040.sh --sram rp2040-keyboard.elf
```

### Diagnose a running board without reloading it

From the verified bundle directory on Tray, use the same qualified SWD adapter as the SRAM loader. If adapters cannot be selected by serial number, connect only the SWD adapter to the host for the probe. Do not start another OpenOCD session at the same time. The probe verifies sample instruction bytes before reading live counters and GPIO status. It does not halt the RP2040, change pad outputs, reset either device, or pop a FIFO.

If the monitor has no picture or stays at `1ST BOOT - WAIT`, run the boot probe without typing. Save both `BEFORE` and `AFTER` firmware and GPIO3 lines and note whether the monitor reports no signal, shows a blank picture with sync, or shows the waiting text.

```sh
openocd -c 'set probe_boot_only 1' -f keyboard-probe.cfg
```

| Observation | Next check |
| --- | --- |
| SRAM code mismatch | Check the loader's hash; the old ELF can blink but does not release reset. |
| GPIO3 `output_enabled=0` or `drive_level=0` after startup | The RP2040 is not actively releasing reset. Do not try to override it with KEY1 or a jumper. |
| GPIO3 `output_enabled=1`, `drive_level=1`, `pad_level=0` with `input_enabled=1` | The RP2040 requests high but reads low; verify the GPIO3 net for loading or a short before proceeding. |
| GPIO3 `output_enabled=1`, `drive_level=1`, `pad_level=1` but no VGA sync | The RP2040 sees reset released locally. Check the same level at J2/U6 pin 43, verify KEY1 is released and confirm the FPGA image and clock/PLL. |
| VGA shows `1ST BOOT - WAIT` | The FPGA ran its bootstrap. Check `stage`, `fault`, `frames`, `invalid_frames`, `selector`, `flags` and `downloaded` for a transport or boot failure. |

Once Applesoft shows `]`, try the keyboard normally. If typing works, skip the probe. If it does not, run OpenOCD with the bundled configuration and without the boot-only option. When prompted, press `A` several times on the Hobbytronics keyboard and save the `BEFORE` and `AFTER` lines.

```sh
openocd -f keyboard-probe.cfg
```

| Observation | Boundary to investigate |
| --- | --- |
| Code mismatch | The sampled SRAM bytes don't match the probe's ELF. No keyboard counters were read. Use a probe built for the actual keyboard-enabled ELF. |
| `stage` not `3`, `fault` nonzero, or `downloaded` not `57367` | Firmware has not completed download or latched a service fault. `invalid_frames`, `selector` and `flags` help narrow it down. |
| `input` unchanged | Firmware saw no RX events. Check that the PIO state machine is `enabled=1`, both input pins are `18`, and GPIO18 reports `input_enabled=1`, `output_enabled=0`, and idle-high. With a 125 MHz RP2040 system clock the 9600-baud divider reads `0x0196e700`. The edge latches can include earlier activity. |
| `input` and `errors` increase | The PIO receives frames but detects a bad stop bit or overrun. Check that GPIO18 itself decodes as non-inverted 9600 8N1 (`A` = `0x41`, `a` = `0x61`). |
| `input` increases, but only `unsupported` or `suppressed` increases | Bytes arrived but the parser or boot gate did not queue them. |
| Keys queued or in flight, `delivered` flat | Check keyboard pending (mask `4` in `flags`) and whether the Apple ROM clears its keyboard strobe. An analyzer can look for selector `00010`, data `01000001` on MOSI for `A`, with CS low. |
| `delivered` increases | The RP2040 sent keys and observed the FPGA latch clear. If nothing echoes, capture the VGA prompt/state and selector-2 MOSI data. |

## 2. Keyboard software

The keyboard receiver uses PIO0, independently of FPGA SPI on PIO1. The cooperative loop polls its eight-word RX FIFO without blocking or using interrupts. At 9600 8N1 one byte takes about 1.04 ms, much longer than an SPI frame. Framing errors and FIFO overruns are counted, not forwarded. The portable 64-byte keyboard queue drops newest on full with a visible counter. No implicit auto-type or replay from the board. Flush buffered keyboard input when new boot starts and before enabling forwarding at download completion.

Initial mapping policy (confirm actual module sequences):
- ASCII letters: map a–z to A–Z for predictable Applesoft command entry during this phase; preserve digits and punctuation including colon, parentheses, quotes, plus, minus, comma and spaces. Shift/caps behavior for ordinary ASCII already handled by host. Preserve existing uppercase; general lowercase support can be enabled in later mode.
- CR 0x0D = RETURN; normalize lone LF 0x0A to CR and collapse a confirmed CR-LF pair into one RETURN.
- BS 0x08 and DEL 0x7F map to BS for left/backspace handling; verify in BASIC.
- Ctrl-C 0x03 and ESC 0x1B are useful, but special host multibyte modifier/function-key sequences must be confirmed before enabling. Ignore unsupported control sequences, NUL and high-bit/non-ASCII data rather than forwarding arbitrary junk. In particular a historical user observed NUL prefix for Ctrl key combinations; do not assume every board firmware emits that prefix. Verify ordinary command typing first, then handle confirmed prefixes with bounded parser state/timeout, discarding the full unsupported sequence instead of leaking suffix into BASIC. No mapping for reset, mouse or buttons.
- Pass only seven-bit key payload to FPGA. Never set Apple D7 explicitly in UART mapping.

On each scheduler pass: while keyboard forwarding enabled, poll selector 5; if flag bit 2 clear and data queued, send selector 2 with current byte; wait until flag 2 clears before advancing to next. Observe the pre-frame status and use one SPI owner. Do not drop or resend a byte after a successful frame; pending can remain until Apple reads and clears strobe. The current RTL supplies D7=1 on key pending at the CPU keyboard read, D6..0 the payload, and retains last character after strobe clear. Apple clears the strobe by reading $C010 or writing $C01x; this does not clear AKD or the retained seven-bit keycode. It is not RP2040's responsibility to clear D7, manufacture memory reads, or route UART directly to CPU. Test back-to-back input, held key/repeat, backspace, return, overflow, and disconnection without deadlock. Keyboard provider is independent of IOMEM response mailbox and boot takes transport priority.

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

The [verification record](05-verification-bringup.md#acceptance-record) gives the measured BASIC reference of **151 / 151 / 236 / 118** at both simulated clocks. The owner confirmed all four `PDL()` commands worked on the physical board; exact physical readings were not reported.

## 4. Manual owner acceptance

With no slot ROMs or disk attached, expect Apple ROM to launch Applesoft BASIC and show an interactive prompt. Let the actual ROM execute; do not inject BASIC prompt or command results from the RP2040. If it lands in monitor or remains in slot scanning, record the displayed screen/CPU path and investigate no-slot startup in simulation rather than introducing an HDD, changing vectors or forcing a jump. A normal documented manual ROM command to enter BASIC may be evaluated if owner agrees, but automatic BASIC prompt is the planned goal.

Marcio types each line separately on the physical keyboard, presses RETURN, reads/captures VGA output:

    PRINT 2+3
    PRINT PDL(0)
    PRINT PDL(1)
    PRINT PDL(2)
    PRINT PDL(3)

Arithmetic must return 5. All paddle readings must be numeric 0–255 and match the simulated reference of the same image and clock profile within an explained quantization tolerance; repeat readings (separate lines) and record actuals. PDL0 and PDL1 should agree, PDL2 highest, PDL3 lowest. The acceptance record must include raw settings and actual BASIC results without falsely claiming direct equality. Test editing a line using BACKSPACE and RETURN before final readings. No hard-coded response values are permitted.
