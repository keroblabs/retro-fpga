# Slot 4 Clock Card (network-backed)

The Apple-facing reference is the working Apple C Emulator
[`clock_card.c`](https://github.com/keroblabs/apple_c_emulator/blob/c51e80f/core/emulator_core/clock_card.c)
and [`clock_src.asm`](https://github.com/keroblabs/apple_c_emulator/blob/c51e80f/core/images/fw/clock_driver/clock_src.asm).
The matching [ProDOS Technical Note #1](https://prodos8.com/docs/technote/01/)
describes the six-field GETLN string. The legacy clock card does not send a
year; ProDOS derives it using its own calendar table. Do not adjust the NTP
year to 1998 (or any other ProDOS-inferred year) in RP2040.

## ROM and slot detection

`rp2040/slot_roms/clock_src.asm` is assembled by the repository's embedded XA
host adapter as exactly 256 bytes, with the original signature bytes at
offsets $00/$02/$04/$06 = $08/$28/$58/$70 and READ/WRITE entry points
at $08/$0B. Both entries retain the original $FF58/stack-based slot detection
and set $2B and X to the slot number times 16. All internal branches are
relative, and the mailbox addresses are absolute. The same binary can be
placed in another external slot (e.g. slot 5) with no assembly changes.

The WRITE entry accepts the ProDOS A=$A3 format-selection convention;
this implementation supports only that clock read format, not arbitrary
legacy mode changes or clock setting. WRITE returns without using IOMEM.
READ requests a fresh snapshot, copies the returned bytes into $0200,
and zero-terminates the result; it preserves $40/$41 and does not write
past $0211. Both READ and WRITE save caller status, mask IRQs with SEI,
and restore status before returning. This prevents Mouse Card interrupts
from interleaving with a Clock Card mailbox transaction.

The RP2040 target defaults `RP2040_ENABLE_CLOCK_ROM` to the Ethernet build
option, i.e. ON for the normal Ethernet build. Enable/disable explicitly
with `-DRP2040_ENABLE_CLOCK_ROM=ON/OFF`. The clock binary is placed in slot 4
of the normal boot download backing image; slot 7 SD ROM is independent.
The payload length and six record headers are unchanged. No FPGA/RTL,
SPI selector or MMU change.

## IOMEM command $20 — GET_CLOCK

Use fixed Slot 7 IOMEM registers for all clock slot placements.

| Address | Access |
|---|---|
| $C0F1 | Wait for bit 7 clear, then write opcode $20 |
| $C0F3 | Wait for bit 7 set before consuming each byte |
| $C0F2 | Read/consume each response byte |

No parameters. RP2040 uses the same SPI selectors 0/1/5 as BOOT_DOWNLOAD.
The existing cooperative transaction state machine sends $60 ACK,
then the 17-byte ASCII string with bit 7 set, then a literal $00 terminator.
For example, 19 Dec 2026 (Saturday) at 19:55:09 UTC:

```text
12,06,19,19,55,09
```

Wire bytes (including ACK and terminator):

```text
60 B1 B2 AC B0 B6 AC B1 B9 AC B1 B9 AC B5 B5 AC B0 B9 00
```

The date and time fields come from one atomic software snapshot
(`network_time_read` at GET_CLOCK reception), not from a series of independent
time reads. The Gregorian calculation uses the actual network year for
month/day and weekday but transmits no year. A failed or not-yet-synchronized
clock returns $60,$00 (empty string) immediately, with the ROM clearing
the expected buffer before requesting; no waiting for NTP, invented date or
faulting the boot. ProDOS's response to an empty/unavailable clock is
version-dependent: wait for NTP before relying on timestamps.

The existing byte handshakes and deadlines apply; clock requests don't
alter the boot count or ROM download status. Once NTP has synchronized,
the existing monotonic holdover continues serving the clock even during
network loss or an Apple CPU reset. UTC is used for now, no timezone/DST
conversion or writable clock setting. An RP2040 reset loses the volatile
clock until another NTP sample arrives.

## Verification and hardware acceptance

Native tests:
- `firmware.native_clock`: unavailable clock, one immutable snapshot,
  all response bytes including terminator, held mailbox, repeated request,
  day rollover, independent boot counters and existing CPU reset.
- `firmware.clock_rom_cpu` (enable `RP2040_ENABLE_CLOCK_ROM=ON` on the native
  test build): executes the real assembled ROM on the existing software
  65816 CPU with the production IOMEM C service, at slots 1, 4 and 5;
  validates the signature, entry points, slot discovery, fixed mailbox,
  buffer boundaries and empty-clock response.
- `firmware.rom_parity`: both Slot 4 and Slot 7 images compared byte for
  byte against the existing desktop ROM backing and boot stream.

On devel, configure/build the existing Ethernet RP2040 build, leaving
`RP2040_ENABLE_SDCARD_ROM=ON` and enabling `RP2040_ENABLE_CLOCK_ROM=ON`.
Load only the RP2040 SRAM ELF using the normal workflow. Verify the target
build and size first. Boot ProDOS from the existing SD card; check Telnet
status has acquired NTP, create a new file and inspect its date/time in
the ProDOS directory. The inferred year will depend on the installed
ProDOS version/year table (19 Dec 1998 and 19 Dec 2026 are both Saturdays).
Do not change the actual UTC in Telnet to match the inferred year.
Repeat after a simple CPU reset and verify Slot 7, keyboard and Telnet still
work. No physical hardware test is claimed by this document.
