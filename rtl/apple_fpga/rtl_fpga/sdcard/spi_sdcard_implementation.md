# Slot 7 SD-card SPI block

`spi_sdcard_block` provides a CPU-programmed SD-card command interface at
`$00:C0F4-$00:C0FC`. Firmware loads a command number and four argument bytes;
the hardware frames the command, calculates CRC7, clocks the transaction,
and transfers response data through one 512-byte RAM.

The SD protocol reference is [sdcard_spi.md](sdcard_spi.md). This document
defines the hardware and slot-ROM contract. See [the Fedora guide](sdcard-fedora.md)
for the media layout, partitioning, and image installation.

## RTL organization

| File | Responsibility |
| --- | --- |
| [spi_sdcard_block.v](spi_sdcard_block.v) | Slot decode, registers, CPU buffer pointer, RAM arbitration, card-detect synchronization |
| [spi_sdcard_command.v](spi_sdcard_command.v) | Command loading, `01` framing bits, incremental CRC7 |
| [spi_sdcard_engine.v](spi_sdcard_engine.v) | Startup clocks, SD responses, data tokens, block transfers, CRC16, timeouts, CS sequencing |
| [spi_sdcard_byte.v](spi_sdcard_byte.v) | SPI mode-0 byte serializer and receiver with programmable clock divider |
| [../p_memory/pram.v](../p_memory/pram.v) | Existing synchronous 512 x 8 sector RAM |

```mermaid
flowchart LR
    CPU[Slot 7 CPU registers] --> Loader[Command loader and CRC7]
    Loader --> Engine[SD transaction controller]
    CPU <--> RAM[512 x 8 PRAM]
    Engine <--> RAM
    Engine --> Byte[SPI byte engine]
    Byte <--> Card[SD card]
```

All sequential logic runs on `clk`. SCK is an output signal, not an internal
clock domain. The only bulk data storage is the requested PRAM instance;
the command and protocol state use small registers.

## Module and integration requirements

The top-level interface includes an active-low `sd_card_detect_n` input and
an active-high `spi_bus_cs` output for the CPU read-data mux.
A low card-detect input means a card is present. The input passes through
two synchronizer flip-flops, and `$C0F4` bit 4 reports its
active-high inverse. Tie the input low when no physical detector exists.
Detection is status only: removing a card does not abort a transaction.

- `reset_n` is active low and resets the control logic asynchronously. It
  raises CS, lowers SCK, and raises MOSI. It does not clear the sector RAM.
- `cpu_rw = 1` means read; zero means write.
- `cpu_phi` is a **one-`clk`-cycle acceptance pulse per CPU access**, driven by
  the selected CPU-side rise enable in [apple_system](../apple_system/apple_system.v).
  It is not the raw CPU phase. The local mux captures the buffer byte on that
  edge before its pointer changes. CPU-mapped DMA uses the same local bus;
  direct-memory DMA bypasses it.
- Selection requires `C0XX_N = 0`, `cpu_addr[23:4] = 20'h00C0F` and the low
  nibble in `$4..$C`. The block subtracts four once and uses that same offset
  for reads, writes, and buffer-pointer changes. Other slots and banks do not alias.
- `spi_bus_cs` is combinational and asserts when `C0XX_N = 0`, the address is
  in `$00:C0F4-$00:C0FC`, and `cpu_rw = 1`. Use it to select `cpu_rdata` in
  the system data-bus mux. It is independent of `cpu_phi` and transaction busy,
  matching the read-bus ownership convention used by `softsw_bus_cs`.
  Writes, other slots/banks, and deasserted I/O selection leave it low.
- Unselected addresses and writes return `0xFF` on the SD output with
  `spi_bus_cs` low. In the system mux, `$C0F1–$C0F3` select IOMEM only; the
  old four-byte mailbox mirrors are removed. `$C0F0` and `$C0FD–$C0FF` are
  unclaimed and read as zero on the FPGA. IOMEM and SD have separate SPI pins.
- Because PRAM has a synchronous read port, allow **two system clocks between
  consecutive buffer accesses**, including after resetting the pointer or
  observing busy clear. Present the CPU address before the completion pulse.
  A normal 6502 bus cycle provides this margin; there is no wait-state output.
- The host supplies suitable card power, 3.3 V I/O, pin assignments, and board
  timing constraints. MISO is sampled on the generated SCK rising edge;
  detector synchronization does not apply to this SPI data path.

The card should be powered and inserted when the startup sequence runs. For
insertion after startup, reset this peripheral after card power stabilizes so
that it supplies fresh startup clocks. Resetting the FPGA logic does not power
cycle the physical card; firmware must handle recovery/reinitialization if a
previous operation was interrupted.

### Parameters and SPI rate

| Parameter | Default | Meaning |
| --- | --- | --- |
| `CLOCK_HZ` | `100_700_000` | Actual system clock frequency |
| `INIT_SPI_HZ` | `400_000` | Initial SPI frequency ceiling; choose 100-400 kHz |
| `POWERUP_CYCLES` | `ceil(CLOCK_HZ / 1000)` | Settling delay before startup clocks |
| `READ_TIMEOUT_CYCLES` | `CLOCK_HZ / 5` | Read-token deadline, nominally 200 ms |
| `BUSY_TIMEOUT_CYCLES` | `CLOCK_HZ` | Pre-command ready and post-write busy deadlines, nominally 1 s |
| `MIN_SPI_DIVIDER` | `0` | Divider floor applied to the engine; production FPGA sets 3 |

Each SCK half-period is `effective divider + 1` system clocks:

```text
effective divider = max(programmed divider, MIN_SPI_DIVIDER)
SCK frequency = CLOCK_HZ / (2 * (effective divider + 1))
reset divider = max(ceil(CLOCK_HZ / (2 * INIT_SPI_HZ)) - 1, MIN_SPI_DIVIDER)
```

At 100.7 MHz, the reset divider is 125, giving approximately 399.6 kHz.
The 16-bit divider range is 0-65535. Parameters must give a reset divider in
that range, and all timeout/delay parameters must be positive. Configure
`CLOCK_HZ` correctly for the integrating design. Keep the initialization
frequency within the SD specification's range.

Firmware may change the divider after card initialization. Select a rate
supported by the card and board; default-speed operation is limited to
25 MHz unless an appropriate higher-speed mode has been negotiated. Divider
registers are writable only while idle and retain the programmed value on
readback. The engine snapshots the effective divider at transaction start.
The production maximum is 6.294 MHz at 50.35 MHz or 12.588 MHz at 100.7 MHz.

## Register map

| Address | Read | Write |
| --- | --- | --- |
| `$C0F4` | Control/status described below | Write-one control strobes |
| `$C0F5` | Last R1 response; reset/start value `0xFF` | Next command/argument byte |
| `$C0F6` | Buffer byte, then increment pointer | Buffer byte, then increment pointer |
| `$C0F7` | Last hardware error code | Ignored |
| `$C0F8` | SPI divider bits `[7:0]` | SPI divider bits `[7:0]`, idle only |
| `$C0F9` | SPI divider bits `[15:8]` | SPI divider bits `[15:8]`, idle only |
| `$C0FA` | Transfer length bits `[7:0]` | Ignored |
| `$C0FB` | Bits `[1:0]` = transfer length `[9:8]`; other bits zero | Ignored |
| `$C0FC` | Last read start/error token or write data-response token | Ignored |

### `$C0F4` control/status

| Bit | Read | Writing a one |
| --- | --- | --- |
| 7 | Zero | Begin/restart command loading; clear command shift register and CRC7 |
| 6 | One while startup/transaction/trailing clocks are active | Start a transaction if idle |
| 5 | Zero | Reset CPU buffer offset to zero |
| 4 | One if the synchronized detector reports a card | Ignored |
| 3:0 | Zero | Ignored |

Bits 7 and 5 are immediate strobes and never remain set on reads. Bit 6
reports the actual busy state; completion clears it without requiring a
read-to-clear operation. A busy read has no side effect. Writing a zero does
not cancel a transaction. A start written while busy is ignored.

Command loading and the CPU buffer pointer are independent. `0x80` clears
only command-loading state; `0x20` resets only the buffer offset. Bits may be
combined, for example `0xA0` before loading a command and filling a write
buffer. Set the start bit after loading the complete packet.

### Command loading and R1

1. Write `0x80` to `$C0F4`.
2. Write the command number, **without `0x40`**, to `$C0F5`.
3. Write four argument bytes, most significant byte first, to `$C0F5`.
4. Write `0x40` to `$C0F4`.
5. Poll `$C0F4` bit 6 until zero, then inspect `$C0F5` and `$C0F7`.

The loader forces the first byte's two framing bits to `01`, calculates CRC7
over the framed command and arguments, and appends the CRC/end byte when
transmitting. It has **no five-byte write limit**: additional writes continue
shifting and updating the CRC. Firmware is responsible for loading exactly
one command byte and four argument bytes. Invalid/incomplete command loading
has no defined transaction meaning.

Writing `0x80` again restarts loading even during a transaction. The active
packet is snapshotted at start, so a new packet can be prepared independently.
There is no queued start request; firmware must wait for idle before starting
the next transaction.

R1 is stored separately in `$C0F5`; it does not occupy buffer byte zero. A
normal initialization command may return `0x01` (idle); ordinary transfers
require `0x00`. See [the R1 bit definitions](sdcard_spi.md#r1-and-extended-responses).

### Buffer ownership, offsets, and length

The CPU pointer is nine bits and wraps from 511 to zero. Each completed
`$C0F6` read or write advances the same pointer once. Reset it explicitly with
bit 5 before consuming a response or filling a block.

The SD engine always transfers starting at RAM offset zero, independently of
the CPU pointer. While busy, it owns the RAM: CPU buffer reads return `0xFF`,
writes are ignored, and neither advances the pointer. The CPU can still
reset its pointer with bit 5 while busy.

The RAM is neither initialized nor cleared. Short responses overwrite only
their returned bytes; all other offsets retain previous contents. A failed
transfer can also leave partial or stale data. The ten-bit transfer length
is cleared at transaction start and counts response/payload bytes stored in
RAM, or payload bytes sent for CMD24. It excludes R1, data tokens, and CRC.
It can be 512 (`$C0FB:$C0FA = 0x0200`). Inspect length after busy clears;
a nonzero length does not certify validity when the error code is nonzero.

## Implemented command behavior

| Command | Hardware data phase after R1 | Completed length |
| --- | --- | --- |
| CMD0, CMD16, CMD55, CMD59, ACMD41 | R1 only | 0 |
| CMD8 | Four R7 bytes into buffer `[0:3]` | 4 |
| CMD58 | Four OCR bytes into buffer `[0:3]` | 4 |
| CMD13 | One additional R2 status byte into buffer `[0]` | 1 |
| CMD9, CMD10 | Wait for `0xFE`, receive 16 CSD/CID bytes and check CRC16 | 16 |
| CMD17 | Wait for `0xFE`, receive 512 bytes and check CRC16 | 512 |
| CMD24 | Send `0xFE`, 512 buffer bytes and CRC16; decode data response and wait for programming busy release | 512 |
| CMD38 | Wait for busy release after R1 | 0 |
| Other opcodes | R1 only | 0 |

CMD32/CMD33 can use the generic R1-only path before CMD38, but erase ranges,
write protection, and command sequencing remain firmware responsibilities.
The generic path is suitable only for commands that actually have an R1-only
response. CMD12, CMD18, CMD25, CMD6 data transfers, SCR/SD-status application
commands, MMC, SDIO, and SDUC are not implemented. In particular, application
command 13 is not distinguished from CMD13. Do not issue these unsupported
data/response forms through the generic path.

The engine does not track card generation, HCS, CCS, block length, or logical
sector numbers. Firmware supplies the complete argument. ACMD41 still
requires a separate CMD55 transaction for **every** attempt. The controller
does not automatically prepend CMD55, retry commands, initialize the card,
or issue CMD13 after a write.

Every command has valid CRC7, every write includes valid CRC16, and read
data CRC16 is always checked. These calculations also support firmware that
enables card CRC checking with CMD59. CRC16 uses polynomial `0x1021`, initial
value zero, no reflection, and no final XOR. Response extension bytes such as
OCR have no data-block CRC suffix.

## Completion and error handling

CS stays low from command selection through its response and any data/busy
phase. The engine sends a ready-poll byte before commands other than CMD0.
It sends a gap byte before the CMD24 token and consumes both read CRC bytes.
Every completion, including an error, raises CS and sends eight trailing
clocks with MOSI high before clearing busy.

On reset the block first waits `POWERUP_CYCLES`, then generates exactly
80 clocks with CS and MOSI high. Bit 6 remains set throughout this startup.
No SD command is automatically sent. Starts written during startup are ignored.

| `$C0F7` | Meaning |
| --- | --- |
| 0 | No hardware error |
| 1 | Card did not become ready before command |
| 2 | No R1 response within ten received bytes |
| 3 | Read start token timed out |
| 4 | Read data-error token or unexpected token; inspect `$C0FC` |
| 5 | Read data CRC16 mismatch; received bytes remain in RAM |
| 6 | Write rejected for CRC error (`token & 0x1F = 0x0B`) |
| 7 | Other write rejection, invalid response, or no write response |
| 8 | Programming/erase busy did not release before deadline |
| 9 | R1 error bits set, or a data command was attempted while card remained idle |

R1 and write-response polling each allow ten byte transfers, covering the
normal response delay with a small margin. Read-token and busy waits use
system-clock deadlines, so changing the SPI divider does not scale their
intended duration. Timeouts are checked at byte boundaries; completion can
exceed the configured deadline by roughly one SPI byte plus control cycles.

Errors persist until reset or the next accepted transaction. They are not
cleared by reads or by resetting the command loader. An illegal CMD8 on a
legacy card returns R1 `0x05`, error 9, and length zero; firmware recognizes
that specific response as the legacy initialization branch. Other errors
must not be silently treated as a legacy card.

The controller preserves CMD13's second status byte in buffer zero without
interpreting it. Error zero for CMD13 therefore still requires firmware to
check that byte. A successful CMD24 ends when its accepted payload finishes
programming; firmware should then issue CMD13 to check the final card status.
An interrupted or timed-out write has an uncertain result and needs recovery.

## Firmware sequences

### Initialize and identify CCS

1. After reset, poll bit 6 until the settling delay and 80 free clocks finish.
   When reinitializing without a peripheral reset, first restore a divider
   giving 100-400 kHz.
2. Execute CMD0, argument zero. Require R1 `0x01` and error zero.
3. Execute CMD8, argument `0x000001AA`. For R1 `0x01` and error zero, reset
   the buffer pointer and read four bytes; expect `00 00 01 AA`. For the
   specific R1 `0x05`/error 9 result, select the legacy SDSC path.
4. Repeatedly execute CMD55 followed by ACMD41. Use ACMD41 argument
   `0x40000000` when CMD8 succeeded and zero for the legacy path. Stop when
   ACMD41 R1 is zero. Firmware must allow at least one second overall, plus a
   small margin; the engine times individual transactions, not this retry loop.
5. Execute CMD58 and require R1/error zero and length four. Reset the buffer
   pointer and read the OCR, most significant byte first. In its first byte,
   bit 7 indicates power-up complete and bit 6 is CCS. Check the supported
   supply-voltage window too. CCS is valid after initialization when CMD8 was
   accepted; on the legacy path select byte addressing.
6. If CCS is zero or the card is legacy, execute CMD16 with argument 512.
   SDHC/SDXC use a fixed 512-byte sector size.
7. Optionally program a faster divider while idle.

The command-loading operation can be expressed as the following C-style
pseudocode. `wait_idle_with_timeout()` is a firmware helper with a bounded
polling deadline; use volatile byte accesses, with `reg` starting at `$C0F4`.

```c
wait_idle_with_timeout();
reg[0] = 0x80;
reg[1] = command_number;
reg[1] = (uint8_t)(argument >> 24);
reg[1] = (uint8_t)(argument >> 16);
reg[1] = (uint8_t)(argument >> 8);
reg[1] = (uint8_t)argument;
reg[0] = 0x40;
wait_idle_with_timeout();
r1 = reg[1];
hardware_error = reg[3];
```

### Read a sector

Compute `argument = lba` for SDHC/SDXC or `lba * 512` for SDSC, with range
checking. Execute CMD17 and wait for completion. Require R1 zero, error zero,
and length 512. Write `0x20` to `$C0F4` and read 512 bytes from `$C0F6` into
the firmware destination. The engine has already consumed and checked CRC16.

### Write a sector

Wait for idle, write `0x20` to `$C0F4`, and write exactly 512 payload bytes
to `$C0F6`. Execute CMD24 with the converted address and wait for completion.
Require R1 zero, error zero, and length 512. Then execute CMD13, require R1
and hardware error zero, reset the pointer, and require buffer byte zero
to be zero as well. No explicit erase or stop token is needed for CMD24.

## Slot-7 ProDOS ROM and media

The RP2040 still downloads the Apple and optional slot ROMs at reset. With
`RP2040_ENABLE_SDCARD_ROM=ON`, the [assembled SD ROM](hdd_src_sdcard.asm)
is placed at slot-7 backing offset `$7000`, so the Apple monitor can enter
`$C700` and the driver can use its slot-owned `$C800` expansion window. The
ROM table at `$C7F0–$C7F7` is unrelated to the hardware I/O addresses. Disk
boot then reads S7,D1 block 0 into MAIN `$0800` and enters `$0801` on success.

ProDOS uses unit bit 7 to select drive 2. Each request checks the first MBR
entry (signature, type `0xDA`, start LBA 2048, length 131072 sectors) before
mapping an image block. This adds one sector read per request but avoids
retaining a stale layout after changing media. The two bases are LBA 2048
and 67584; `$FFFF` is padding and rejected on both drives. STATUS reads the
selected volume's ProDOS header. The direct raw ROM calls deliberately skip
partition validation and use absolute card LBAs, so raw writes can overwrite
the MBR, both image slots or the FAT32 partition. Do not invoke them to write
ordinary ProDOS blocks. See the [Fedora media guide](sdcard-fedora.md).

## Tests

Run from the repository root:

```sh
bash rtl/apple_fpga/rtl_fpga/sdcard/tests/run_sdcard_tests.sh
```

The script requires Verilator and a C++20 compiler. It uses a temporary build
directory under `/tmp` and removes it on exit. `APPLE_VERILATOR` can select a
different Verilator executable.

- Strict Verilog-2005 `--Wall` lint at 100.7 MHz and 50.35 MHz.
- Command-loader tests against polynomial long division, including known
  CMD0/CMD8 CRCs, random packets, reloads, and loading beyond five bytes.
- SPI byte loopback at dividers 0 through 7, checking edge counts, half-periods,
  MSB-first serialization, busy behavior, and reset.
- Register-level integration against a behavioral SD card that observes only
  the external SPI pins. It validates command and data CRCs and models SDHC,
  version-2 SDSC, and legacy initialization.
- Sector write/read comparison, full 512-byte boundaries, pointer wrap and
  mixed accesses, short-response stale RAM, CMD9/CMD10/CMD13/CMD38, full address
  decoding, CPU read-bus selection, card detection, busy ownership, command
  snapshot/reload, and divider write protection. Sector transfers also exercise
  divider zero and CPU buffer reads spaced at the minimum two system clocks.
- Response-delay boundaries, immediate read token, accepted/rejected/absent
  write responses, no programming-busy interval, CRC corruption, R1 errors,
  missing responses/tokens, persistent busy, recovery, and mid-command reset.

The standalone SD simulations run at 2.4 and 2.8 MHz with shortened delays.
Production-bus CTest `system.sd_iomem` tests independent pending flags, data,
buffer offsets, concurrent wire transfers and the divider floor. With
`INTEGRATION_HARDWARE_CPU=ON`, `hardware_cpu.sd_boot_sdhc` and
`hardware_cpu.sd_boot_sdsc` run the assembled driver through both SPI links,
status/read/write on both units, padding rejection, and invalid-MBR rejection.
`hardware_cpu.sd_prodos_image` uses the repository's real boot disk image.
See [the integration suite](../integration_verification/README.md).
Digital simulation and [Quartus fitting](../../../../quartus/cyclonev/apple_iie/README.md)
do not certify the socket or external SD timing. Qualify the physical board
with disposable media before release.
