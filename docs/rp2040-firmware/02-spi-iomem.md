# 02 — SPI GPIO transport and IOMEM protocol

## Authority and physical mapping

Primary authority is the current branch's [apple_system_spi.v](../../rtl/apple_fpga/rtl_fpga/apple_system/apple_system_spi.v), [apple_system_iomem.v](../../rtl/apple_fpga/rtl_fpga/apple_system/apple_system_iomem.v) and [board top](../../rtl/apple_fpga/rtl_fpga/board/apple_iie_cyclonev_top.v). The older desktop wire scheduler at `emulators/apple_iie/cpld/rtl_spi_slave.cpp` is useful for framing, not for assuming a safe board bitrate. The current FPGA SPI state machine is master-clocked, with two-flop pin synchronization and edge detect. Clock profiles are 50.35 MHz (board default, 19.86 ns period) and 100.7 MHz (9.93 ns).

| RP2040 GPIO | Net | FPGA ball | RP2040 direction |
| --- | --- | --- | --- |
| 4 | J2_IO42 / MISO | U11 | input |
| 5 | J2_IO41 / CSn | U12 | output, idle high |
| 6 | J2_IO40 / SCK | V9 | output, idle low |
| 7 | J2_IO39 / MOSI | V10 | output, idle low |

Use SIO GPIO throughout, not SPI0 peripheral mode despite the valid mux group. Active-low chip select. 3.3 V logic, common ground, no GPIO5V. Verify the fitted QSF and installed board. FPGA weak CS pull-up does not replace active idle. Initialize MOSI/SCK low and CS high before enabling output; keep MISO input always. Allow synchronized CS-high/SCK-low idle after reset so the slave arms.

## Exact transaction (legacy ABI preserved)

Each exchange is one `frame(selector, data) -> {flags, data}`. No arbitrary byte alignment, no 16-bit padding, no CS pulse between selector and data. Five selector bits and eight data bits, MSB first (13 sampled payload clocks). MOSI word = ((selector & 0x1f) << 8) | data. MISO returns five status bits followed by eight data bits; read during the **low** phase, sufficiently before the next rising edge. RTL shifts on synchronized rising edges; sampling after the rising edge can lose a bit.

1. CS high, SCK low, MOSI low. Hold idle low interval.
2. Keep CS high. Pulse SCK **five full clocks**, ending low. Each rising edge refreshes the status shifter. Do this before *every* selected frame, even a poll.
3. With SCK low, assert CS low. Wait the configured low/setup interval so the synchronized falling CS is recognized before the first SCK rising edge.
4. For bit 12 down to 0: SCK low; set MOSI; wait the low/setup interval; sample MISO and shift into a 13-bit result; raise SCK; wait high interval; lower SCK. MOSI must remain stable through high and until next low setup.
5. With CS still low, MOSI=0, emit **one legacy trailing clock**, do not sample/append it. FPGA commits on payload edge 13, tolerates edge 14 and saturates; never generate additional selected clocks. Finish SCK low and hold.
6. Deassert CS only with SCK low. MOSI low; hold interframe idle. Decode flags=(result >> 8)&0x1f, data=result&0xff.

Example selector 1 with data 0xA5 transmits 00001 10100101. Selector 5 transmits 00101 00000000 for a no-op poll. MISO status order (first bit to fifth): 0, 0, keyboard pending, controller-to-Apple pending, Apple-to-controller pending. Status is the advertised pre-frame snapshot, not a post-write acknowledgement. Poll returns 0xFF in its data field.

### Initial time budget (proposed; verify before hardware)

Use a **2 microsecond minimum half-period** for SCK (nominal maximum 250 kHz; overhead reduces actual rate), with at least 2 us for CS setup, CS hold and interframe low idle. The Pico adapter uses the SDK timer and adds one timer tick to each delay so microsecond quantization cannot shorten it below the requested minimum; the simulated GPIO adapter advances exactly the requested microseconds. This gives about 100 master cycles per half at 50.35 MHz, ample margin for CDC, status load, MISO settling and CPU-phase publication. Use actual measured minimum pulse and setup times, not nominal average. Do not optimize to the old CPLD model's ~1.15 MHz just because it worked in simulation. Do not increase bitrate unless both clock-profile pin tests and actual scope/logic-analyzer evidence establish a safe limit. A 5 us half-period (100 kHz maximum) is an optional conservative diagnostic profile if necessary; a working slower rate is preferable to raising one prematurely.

The slave **samples** SCK with the FPGA PLL clock; it does not generate SCK. The board design selects 50.35 MHz nominal and the devel Quartus fit reported 50.36 MHz (19.859 ns). The separate wire clock is driven by RP2040 on GPIO6 and is at most 250 kHz in the default build. Measure that pin with an analyzer to confirm its physical rate.

The 19 clocks/frame consume at least 76 us at 250 kHz, or 86 us including the firmware's guards. BOOT_DOWNLOAD has 57,367 outgoing bytes including ACK; the write and consumption-poll frames account for almost the entire 9.87-second simulated transfer. Timer quantization, GPIO overhead and additional polls can make the board transfer longer. One full selected frame should be short and bounded. Allow interrupts only if they cannot shorten delays or manipulate SPI; never call SPI from IRQ. Validate actual longest frame with UART active. No SPI transactions from multiple cores or contexts.

## Register selectors

| Decimal | Hex | Function | Contract |
| ---: | --- | --- | --- |
| 0 | 00 | APL2CTRL | Consume an Apple-written byte only when advertised flag bit 0 is set; absent byte returns FF, not proof of data |
| 1 | 01 | CTRL2APL | Write one response byte only if previous pending cleared; flag bit 1 |
| 2 | 02 | KEYBOARD | Write one seven-bit ASCII character; pending flag bit 2 |
| 3 | 03 | PDL0 | fixed 128 / 80 hex |
| 4 | 04 | PDL1 | fixed 128 / 80 hex |
| 5 | 05 | NONE | status-only, non-destructive poll |
| 6 | 06 | PDL2 | fixed 200 / C8 hex |
| 7 | 07 | PDL3 | fixed 100 / 64 hex |
| 8 | 08 | Buttons | write 00, all three deasserted |
| 9–13 | 09–0D | DMA staging/control | unused, prohibited in this firmware |
| 14 | 0E | reserved | unused |
| 15/16 | 0F/10 | DMA data/status read | not required, reserved for separate verification |

Note that selector 5 is **not** paddle 2. Slot command opcode 0x10 is an IOMEM byte, not SPI selector 16. Do not infer pending flag indexing from paddle selectors. Only flags 0/1/2 are meaningful.

## CPU-visible IOMEM

| Apple address | Operation |
| --- | --- |
| $C0F1 | write command/parameter when previous Apple-to-controller pending clear; read bit 7 = pending |
| $C0F3 | read bit 7 = controller-to-Apple ready/pending |
| $C0F2 | read response byte and consume/clear pending; reading while empty returns zero |
| $C000–$C00F | keyboard read decode, D7 strobe and seven-bit character per RTL |
| $C010 | Apple clears keyboard strobe by write (current IOU clears via qualified C01X write); use ROM's real access pattern, not a firmware clear |

Mailbox is one byte, not a FIFO. FPGA rejects writes while the corresponding byte is pending. RP2040 is the only producer on controller-to-Apple and keyboard latches; CPU is the other producer on Apple-to-controller. Do not infer success from absence of an error return; enforce flow control.

### Receive from Apple

Poll selector 5 until flags & 1. Only then issue selector 0. Check that the selector-0 frame itself advertised flag bit 0 before accepting data; 0xFF is a legitimate payload and cannot serve as an idle sentinel. If flag disappeared, re-evaluate state, never fabricate data. A read with no pending leaves mailbox unchanged. The FPGA snapshots status at CS-high preamble; requests arriving after snapshot are caught on a later poll.

### Send to Apple

Poll selector 5 until bit 1 clear; only then issue selector 1 with one byte. Wait for subsequent poll(s) until bit 1 clear again before advancing the response cursor. This clear may be seen immediately if Apple has already consumed the byte; do not require observing a busy-high poll. Never write during pending; do not resend a byte merely because a subsequent poll is clear. Distinguish pending wait before send from wait after send and count completed bytes only after consumption. Same rule for selector 2 and flag bit 2; independent mailbox but same SPI bus owner.

### IOMEM command lifecycle

Idle polling has no timeout: Apple may be silent for hours. Once selector 0 receives 0x10 (BOOT_DOWNLOAD), ACK 0x60 via selector 1, wait for consumption, then run the one-byte-at-a-time response of document 03. Unknown opcode: response 0x55, wait consumed, return idle; no HDD or other commands registered. Do not ACK an unregistered command. The boot handler has one-byte request length including opcode; there are no parameter bytes. No concurrent commands.

Active phase deadlines use monotonic time, not number of main-loop calls. Proposed initial defaults: 250 ms per active IOMEM byte/ACK wait; total download deadline 120 s (measure with conservative bitrate; adjust only on evidence). If image unavailable send error envelope where possible; malformed command handler state or active deadline expiry faults. Idle keyboard mailbox may remain pending for arbitrarily long while BASIC is not reading, so track keyboard backpressure separately from the IOMEM boot watchdog. Record progress and last flags. No timer expiry should create another SPI write. Reset both endpoints if framing/consumption uncertain. No automatic boot retry on the same partially downloaded memory.

## Required transport proof

Native pin-trace tests must compare edge count, idle, polarity, minimum delay, MSB order, low-phase samples and flag decoding. Then execute this exact C function against the Verilated current FPGA SPI/CPU boundary; drive GPIO changes and advance the actual master oscillator for each requested time (fractional accumulator if needed). No behavioral replacement of the FPGA in the integration acceptance. At both profiles include 0x00, 0xFF, 0xA5, 0x5A payloads; all mailbox busy/clear states; no stale consume; keyboard and paddle writes, reset held CS low and safe rearm at idle. See 05.
