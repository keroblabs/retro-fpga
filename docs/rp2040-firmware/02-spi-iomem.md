# 02 — SPI GPIO transport and IOMEM protocol

## Authority and physical mapping

Primary authority is the current branch's [apple_system_spi.v](../../rtl/apple_fpga/rtl_fpga/apple_system/apple_system_spi.v), [apple_system_iomem.v](../../rtl/apple_fpga/rtl_fpga/apple_system/apple_system_iomem.v) and [board top](../../rtl/apple_fpga/rtl_fpga/board/apple_iie_cyclonev_top.v). The older desktop wire scheduler at `emulators/apple_iie/cpld/rtl_spi_slave.cpp` is useful for framing, not for assuming a safe board bitrate. The current FPGA SPI state machine is master-clocked, with two-flop pin synchronization and edge detect. Clock profiles are 50.35 MHz (board default, 19.86 ns period) and 100.7 MHz (9.93 ns).

| RP2040 GPIO | Net | FPGA ball | RP2040 direction |
| --- | --- | --- | --- |
| 4 | J2_IO42 / MISO | U11 | input |
| 5 | J2_IO41 / CSn | U12 | output, idle high |
| 6 | J2_IO40 / SCK | V9 | output, idle low |
| 7 | J2_IO39 / MOSI | V10 | output, idle low |

Use PIO1 for SPI framing, not SPI0 peripheral mode despite the valid mux group. Active-low chip select. 3.3 V logic, common ground, no GPIO5V. Verify the fitted QSF and installed board. FPGA weak CS pull-up does not replace active idle. Initialize MOSI/SCK low and CS high before switching the output mux to PIO; keep MISO input always. Allow synchronized CS-high/SCK-low idle after reset so the slave arms.

## Exact transaction (legacy ABI preserved)

Each exchange is one `frame(selector, data) -> {flags, data}`. No arbitrary byte alignment, no 16-bit padding, no CS pulse between selector and data. Five selector bits and eight data bits, MSB first (13 sampled payload clocks). MOSI word = ((selector & 0x1f) << 8) | data. MISO returns five status bits followed by eight data bits; read during the **low** phase, sufficiently before the next rising edge. RTL shifts on synchronized rising edges; sampling after the rising edge can lose a bit.

1. CS high, SCK low, MOSI low. Hold idle low interval.
2. Keep CS high. Pulse SCK **five full clocks**, ending low. Each rising edge refreshes the status shifter. Do this before *every* selected frame, even a poll.
3. With SCK low, assert CS low. Wait the configured low/setup interval so the synchronized falling CS is recognized before the first SCK rising edge.
4. For bit 12 down to 0: lower SCK and set MOSI, sample MISO halfway through the low phase, then raise SCK for the high interval. MOSI remains stable through the high phase.
5. With CS still low, MOSI=0, emit **one legacy trailing clock**, do not sample/append it. FPGA commits on payload edge 13, tolerates edge 14 and saturates; never generate additional selected clocks. Finish SCK low and hold.
6. Deassert CS only with SCK low. MOSI low; hold interframe idle. Decode flags=(result >> 8)&0x1f, data=result&0xff.

Example selector 1 with data 0xA5 transmits 00001 10100101. Selector 5 transmits 00101 00000000 for a no-op poll. MISO status order (first bit to fifth): 0, 0, keyboard pending, controller-to-Apple pending, Apple-to-controller pending. Status is the advertised pre-frame snapshot, not a post-write acknowledgement. Poll returns 0xFF in its data field.

### PIO timing (verify on hardware)

The [PIO program](../../rp2040/source/fpga_spi.pio) uses four ticks per SCK period. At **2 MHz nominal** its tick rate is 8 MHz: approximately 250 ns high, 250 ns low, 500 ns from CS assertion to the first rising edge, and 250 ns from the last falling edge to CS release. At 50.35 MHz this gives roughly 12 master cycles per half-period for synchronized input detection and MISO settling. Fractional PIO division can vary individual phases by a system-clock tick. Measure minimum intervals and MISO setup on the board, not only average SCK frequency. Diagnostic builds can set `RP2040_SPI_HZ` to `250000` or `100000` without changing the framing.

The slave **samples** SCK with the FPGA PLL clock; it does not generate SCK. The board fit selects 50.35 MHz nominal and the separate on-wire SCK is driven by RP2040 on GPIO6.

The 19 clocks/frame plus guards take about 10.5 µs at 2 MHz before CPU/FIFO overhead. BOOT_DOWNLOAD has 57,367 outgoing bytes including ACK; the write and consumption-poll frames take about 1.81 s in the nominal-rate simulation. Measure actual download time on hardware. One cooperative caller owns SPI and queues only one PIO word at a time; the state machine returns to idle after each frame, independent of CPU scheduling. No SPI transactions from IRQ or other cores.

## Register selectors

| Decimal | Hex | Function | Contract |
| ---: | --- | --- | --- |
| 0 | 00 | APL2CTRL | Consume an Apple-written byte only when advertised flag bit 0 is set; absent byte returns FF, not proof of data |
| 1 | 01 | CTRL2APL | Write one response byte only if previous pending cleared; flag bit 1 |
| 2 | 02 | KEYBOARD | Write one seven-bit ASCII character; pending flag bit 2 |
| 3 | 03 | PDL0 | boot default 128; dynamic 0–255 |
| 4 | 04 | PDL1 | boot default 128; dynamic 0–255 |
| 5 | 05 | NONE | status-only, non-destructive poll |
| 6 | 06 | PDL2 | boot default 128; dynamic 0–255 |
| 7 | 07 | PDL3 | boot default 128; dynamic 0–255 |
| 8 | 08 | Buttons | bit 0 SW0, bit 1 SW1, bit 2 SW2; boot default 00 |
| 9–13 | 09–0D | DMA staging/control | unused, prohibited in this firmware |
| 14 | 0E | reserved | unused |
| 15/16 | 0F/10 | DMA data/status read | not required, reserved for separate verification |
| 17 | 11 | CPU reset | data 01 requests a phase-aligned CPU reset; other data ignored |
| 18 | 12 | KEYBOARD_AKD | data 00/01 sets physical any-key-down level; other data ignored; independent of keyboard pending |
| 19 | 13 | MOUSE_IRQ | data 01 asserts CPU IRQ_N low, 00 releases; other values ignored |
| 20 | 14 | VBL_COUNT | read eight-bit rolling counter of FPGA vertical-blank starts; no side effects |
| 21 | 15 | CPU debug snapshot | data A5 takes atomic passive snapshot and resets read cursor |
| 22 | 16 | CPU debug read | returns one snapshot byte and advances cursor on complete frame; FF before snapshot |

Note that selector 5 is **not** paddle 2. Slot command opcode 0x10 is an IOMEM byte, not SPI selector 16. Do not infer pending flag indexing from paddle selectors. Only flags 0/1/2 are meaningful.

## CPU-visible IOMEM

| Apple address | Operation |
| --- | --- |
| $C0F1 | write command/parameter when previous Apple-to-controller pending clear; read bit 7 = pending |
| $C0F3 | read bit 7 = controller-to-Apple ready/pending |
| $C0F2 | read response byte and consume/clear pending; reading while empty returns zero |
| $C000–$C00F | keyboard read decode, D7 strobe and seven-bit character per RTL |
| $C010 | read D7 = any-key-down (AKD); D6..0 = last keycode; read or write clears the keyboard strobe |
| $C011–$C01F | read D7 = corresponding MMU/IOU status; D6..0 = last keycode; writes clear the keyboard strobe, reads do not |

The Cyclone V exposes only the canonical `$C0F1–$C0F3` mailbox registers. Its
former mirrors at `+4`, `+8` and `+12` are no longer IOMEM: `$C0F4–$C0FC`
belong to the [direct FPGA SD controller](../../rtl/apple_fpga/rtl_fpga/sdcard/spi_sdcard_implementation.md).
This does not change the RP2040 transport or the MAX II/desktop address map.

Mailbox is one byte, not a FIFO. FPGA rejects writes while the corresponding byte is pending. RP2040 is the only producer on controller-to-Apple and keyboard latches; CPU is the other producer on Apple-to-controller. Do not infer success from absence of an error return; enforce flow control.

### Receive from Apple

Poll selector 5 until flags & 1. Only then issue selector 0. Check that the selector-0 frame itself advertised flag bit 0 before accepting data; 0xFF is a legitimate payload and cannot serve as an idle sentinel. If flag disappeared, re-evaluate state, never fabricate data. A read with no pending leaves mailbox unchanged. The FPGA snapshots status at CS-high preamble; requests arriving after snapshot are caught on a later poll.

### Send to Apple

Poll selector 5 until bit 1 clear; only then issue selector 1 with one byte. Wait for subsequent poll(s) until bit 1 clear again before advancing the response cursor. This clear may be seen immediately if Apple has already consumed the byte; do not require observing a busy-high poll. Never write during pending; do not resend a byte merely because a subsequent poll is clear. Distinguish pending wait before send from wait after send and count completed bytes only after consumption. Same rule for selector 2 and flag bit 2; independent mailbox but same SPI bus owner.
Selector 18 is a level update, not a mailbox write: send 01 when a mapped USB
key is down, 00 when none remains (including disconnect). It can be sent
regardless of flag bit 2, and never affects the strobe or keycode. Publish
on the physical CPU falling enable like buttons, including when the CPU is
halted. Hard reset clears AKD; CPU-only reset preserves the physical level
but clears the pending character and retained keycode.
Selectors 19/20 implement the [Mouse Card](mouse-card.md). IRQ is a persistent
level published at a CPU falling phase and released on either reset. VBL_COUNT
advances on each actual video-blank rising edge and wraps at 256.

### IOMEM command lifecycle

Runtime opcode $20 (GET_CLOCK) uses the same byte/ACK handshake as
BOOT_DOWNLOAD, returning a fresh high-bit-set clock string or empty NUL
when unsynchronized; see [Clock Card](clock-card.md). This is an opcode,
not a new FPGA selector or mailbox register.
Mouse opcodes $31–$3A use the same mailbox with command-specific raw parameters
and a mandatory $60 ACK followed by the response payload (see Mouse Card).

Idle polling has no timeout: Apple may be silent for hours. Once selector 0 receives 0x10 (BOOT_DOWNLOAD), ACK 0x60 via selector 1, wait for consumption, then run the one-byte-at-a-time response of document 03. Unknown opcode: response 0x55, wait consumed, return idle; no HDD commands registered. Do not ACK an unregistered command. The boot handler has one-byte request length including opcode; there are no parameter bytes. No concurrent commands. A new runtime request may already be pending when
the RP2040 observes consumption of the final prior reply; it is left pending
for the next idle poll. A request before the preceding reply is fully consumed
is still an error.

Active phase deadlines use monotonic time, not number of main-loop calls. Proposed initial defaults: 250 ms per active IOMEM byte/ACK wait; total download deadline 120 s (measure with conservative bitrate; adjust only on evidence). If image unavailable send error envelope where possible; malformed command handler state or active deadline expiry faults. Idle keyboard mailbox may remain pending for arbitrarily long while BASIC is not reading, so track keyboard backpressure separately from the IOMEM boot watchdog. Record progress and last flags. No timer expiry should create another SPI write. Reset both endpoints if framing/consumption uncertain. No automatic boot retry on the same partially downloaded memory.

## Required transport proof

Check edge count, idle, polarity, timing, MSB order and low-phase samples against the assembled PIO words. Use the same nominal pin timing with a test-only wire adapter against the Verilated FPGA and production IOMEM service. At both profiles include 0x00, 0xFF, 0xA5, 0x5A payloads; all mailbox busy/clear states; no stale consume; keyboard and paddle writes; and reset with CS held low followed by safe rearm at idle. See [05](05-verification-bringup.md).

### CPU reset (USB branch)

Selector 17 with data 01 requests local reset; no extra GPIO. After the
bootstrap overlay has exited, RTL asserts reset only at a physical CPU fall,
holds it for 16 CPU periods, and releases at a later physical fall. CPU and
Apple control/translation state (including the language card, DMA and
mailboxes) reset; the loaded ROM/RAM, SDRAM controller, PLL, VGA timebase,
SPI receiver, SD engine, and stored paddle/button values are not hard reset.
The firmware pauses transfers for 1 ms and drops pre-reset queued keys.
A system reset still uses GPIO3 and requires a new coordinated ROM download.
For Open-Apple cold start, firmware first publishes SW0, sends reset, and
holds SW0 for at least 250 ms even if AltL is released immediately.


## Passive CPU diagnostic snapshot (development branch)

Telnet `cpu` queues a snapshot through the normal cooperative SPI owner,
interleaving one diagnostic frame with ordinary idle mailbox polls. It never
requests DMA ownership, halts the CPU or reads Apple memory through the CPU.
It requires a compatible FPGA and the RP2040 firmware to be operational.
A reset, incompatible FPGA or five-second deadline ends the diagnostic request
without faulting the normal Apple service. A busy mailbox can delay it.

Selector 21 with payload A5 captures the registers and both trace buffers in a
single FPGA master-clock edge; selector 22 reads the following 864 bytes in
order. All multibyte fields are little-endian.

| Offset | Value |
| ---: | --- |
| 0 | Version signature D2 (requires matching RP2040 firmware; D1 rejected) |
| 1 | Flags bits 0–7: SPI IRQ asserted, CPU bus error, ready, halted, reset active, bootstrap active, core valid, read |
| 2–4 | Current CPU address (24 bits) |
| 5–7 | Last completed opcode fetch address and byte |
| 8–11 | Completed CPU bus cycles |
| 12–13 | SPI IRQ assertion edges |
| 14–17 | Last vector low address, vector target word |
| 18–19 | Vector pull count (includes reset and software vectors) |
| 20–21 | First-after-IRQ and recent trace counts (max 192/16) |
| 22 | MMU bits 0–7: ALTZP, LC read, LC write, LC bank, RAMRD, RAMWR, SLOTxROM, SLOT3ROM |
| 23–31 | Reserved zero |
| 32–799 | First 192 bus cycles after latest SPI IRQ assertion, oldest first |
| 800–863 | Most recent 16 bus cycles at snapshot, oldest first |

Each trace entry is address low/high, data, flags. Trace flags bits 0–5
are read, opcode fetch, vector pull (VPB low), SPI IRQ asserted, ALTZP,
LC read. The recorder excludes internal CPU cycles and mapped DMA cycles.
The first trace restarts on each new SPI IRQ assertion; both live traces and
counters reset on CPU reset. On the board the external CPU IRQ input is tied
inactive, so the SPI IRQ flag is the relevant physical interrupt source.
The diagnostic does not claim to be a full register debugger, nor does it
capture every master-clock or internal cycle.

For Multiscribe, collect `cpu` before enabling mouse interrupts and again
after the freeze, without resetting in between. Also collect `mouse`.
