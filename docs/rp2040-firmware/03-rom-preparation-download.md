# 03 — Apple ROM preparation and BOOT_DOWNLOAD transport

## 1. ROM sources and host tool

The supported source is the **existing project Apple ROM** at [apple2rom.h](../../emulators/apple_iie/emulator/onboard/apple2rom.h), array apple_rom_bin. It contains exactly 32768 literal bytes (checked at planning baseline), including the high ROM reset vector $FA62 (source offsets 0x7FFC/0x7FFD = 62 FA). Do not fetch a different ROM revision, trim padding or accidentally use the glyph/character ROM. Only use ROM assets the project is entitled to use; no new ROM download/source distribution is needed.

The emulator's [rom_backing.h](../../emulators/apple_iie/emulator/onboard/rom_backing.h) and [rom_backing.c](../../emulators/apple_iie/emulator/onboard/rom_backing.c) define a controller-side source image, 0x20000 (128 KiB). This is **not** the FPGA's physical memory geometry. Start a zeroed image and copy all 0x8000 Apple ROM bytes to source offset 0x8000. Each external slot has a 0x1000-byte source region at slot * 0x1000. Allowed slots are 1, 2, 4, 5, 6, 7; slot 0 is unavailable and slot 3 reserved for internal ROM selection. The existing desktop rom_firmware_init() assembles firmware/harddrive/slot7_hdd.asm and therefore must **not** be called by this milestone's preparation.

For this release all external slot images are absent and intentionally zero-filled, including 0x7000–0x7FFF (slot 7). Explicitly send those zero bytes within the required record; do not omit the region, do not copy a stale slot 7 image, do not register HDD commands, and do not include HDD XA source in the RP2040 build. This matches the initialized empty slot buffers in the desktop backing implementation. Preserve the slot-3 hole: it is never downloaded by this protocol. Apple system image includes the internal slot ROM content at its own offsets and is not modified.

### Implement a deterministic host gatherer

Proposed Python 3 CLI (to be implemented, not present yet):
    
    python3 rp2040/tools/prepare_rom.py \
        --apple-header emulators/apple_iie/emulator/onboard/apple2rom.h \
        --profile basic-no-slots --out-dir rp2040/build/generated

Inputs: exactly one Apple source (default above, optional equivalent 32 KiB raw .bin for future local use); named slot manifest or repeated slot assignments only in a future explicit profile. Strictly parse the named array initializer, not every hex literal in the entire header. Reject missing array, malformed syntax, non-byte constants or incorrect byte count. Confirm vector validity and fingerprint; pin accepted input hash in the manifest/profile or record it for owner review before building. Reject unexpected source change rather than silently selecting a different ROM. Fail on duplicate slots, slot 0/3, out-of-range slot, absent file, invalid profile or oversized input. Slot inputs are not permitted in basic-no-slots.

Outputs (generated in ignored build directory, not committed as duplicate ROM assets):
- apple-system.bin: exact 32768 bytes as gathered, useful for source parity inspection.
- rom-backing.bin: exact canonical 131072-byte controller-side layout for inspection/reference comparison.
- boot-download-v1.bin: payload only, 57363 bytes including six headers and final END; no ACK or response envelope.
- boot-download-v1.h/.c: portable const uint8_t array with exact stream bytes and length, compile-time assertion and CRC/integrity constant; one copy only in firmware. A small controller builds status and length outside this array.
- rom-manifest.json: input source identity, SHA-256 of all logical inputs/output binaries, source and destination offsets, sizes, absent slots, fill byte, payload length, reset vector, version and profile. Deterministic contents across repeated builds; no arbitrary timestamp/absolute path in reproducible fields. Store compiler and Git revision in separate run evidence.

The host tool must validate complete bytes before publication: generate in temporary directory, validate, publish as a complete output set (or ensure the build treats a failed invocation as unusable and never reuses stale successful output). Build dependency should include generator, header, selected ROM input/profile and manifest; missing/invalid source must fail build rather than silently consuming old generated C. A check or verify mode should recompute outputs without overwriting accepted evidence. Check generated header/array length and CRC at startup (bounds-checked). Host SHA-256 verifies artifact identity; wire protocol has no checksum field—adding one would break the receiver. Do not edit generated C by hand.

Future slot gathering: provide explicit slot manifests with either pre-built binary or assembly source and an optional XA path. Reuse the repository's existing XA host tool `rtl/apple_fpga/rtl_fpga/apple_system/xa_host.c` and `generate_boot_rom.py` approach (host compile only). Match `assembler_to_mem` zero-padded 4 KiB output and source-address convention; require correct slot entry/expansion mapping and byte-parity against desktop export. Reject overlap/reserved slot and overflow. Do not auto-assemble unavailable slots, auto-fetch ROMs or enable any firmware outside the selected profile. Blank slots remain zero. Future profiles may add slot ROMs without changing the six-record transport; per-peripheral IOMEM handler implementation will be separate work. For this milestone implement and test the raw binary slot-gathering utility path using synthetic fixtures, and include an explicit documented entry point for XA integration; actual HDD assembly/services remain disabled.

## 2. Wire envelope: immutable v1 ABI

The FPGA [boot_rom.asm](../../rtl/apple_fpga/rtl_fpga/apple_system/boot_rom.asm) and [rom_download_stream.c](../../emulators/apple_iie/emulator/onboard/rom_download_stream.c) are the exact authority. A single Apple command byte $10 is written to $C0F1, then the Apple waits at $C0F3 for bytes and consumes via $C0F2. On valid request respond:

    60 00 E0 13 [six headers and data ranges] 00
    ACK | status | length (BE16) | payload...

ACK is emitted by IOMEM dispatcher exactly once. Status=0x00 success; 0x01 image unavailable and 0x05 malformed request are defined by emulator handler (error length=0). No extra opcode, address, checksum, inter-record ACK or trailer is allowed. Length is big-endian, 0xE013=57363. Total success stream 1 ACK + 3 envelope + 57363 payload = 57367 bytes. Every byte must be individually written using selector 1 and consumed according to document 02. Responses are not raw SPI burst data. Use 32-bit counters even though the defined lengths fit unsigned 16 bits.

## 3. Record table (wire order)

All numbers in this table are hex except where indicated. Header is three literal bytes: record type, destination high byte, count of 256-byte pages. Destination low byte is 00. The boot program verifies **all eighteen header bytes** in order. The controller copies data from canonical source offsets; Apple receiver performs destination address selection.

| Payload header offset | Header bytes | Source range inclusive | CPU destination | Data bytes |
| --- | --- | --- | --- | ---: |
| 0000 | 01 10 10 | 01000–01FFF | $1000–$1FFF | 4096 |
| 1003 | 01 20 10 | 02000–02FFF | $2000–$2FFF | 4096 |
| 2006 | 01 40 40 | 04000–07FFF | $4000–$7FFF | 16384 |
| 6009 | 01 80 40 | 08000–0BFFF | $8000–$BFFF | 16384 |
| A00C | 09 D0 10 | 0C000–0CFFF | $D000–$DFFF, LC bank 1 | 4096 |
| B00F | 01 D0 30 | 0D000–0FFFF | $D000–$FFFF, LC bank 2/common | 12288 |
| E012 | 00 | END (no data) | — | 0 |

Data total 57344 (224 pages); payload = 57344+18+1. A record header is not a byte stream delimiter: payload may contain arbitrary zeros, including all blank slot bytes. Only exact lengths determine boundaries. The region 03000–03FFF remains the slot-3 hole. The source image offsets C000–CFFF are relocated via language card bank 1, preserving the I/O hole at Apple $C000–$CFFF. Do not send raw contiguous 64K or 32K Apple image without the fixed record layout. Do not directly address bank 7 (old CPLD historical memory map) or DMA into memory.

FPGA maps AUX15 (physical backing 0x100000–0x10FFFF, bank 16) as protected ROM storage, not the old CPLD SRAM bank 7. The receiver configures AUX15, ALTZP and RAMWR; handles LC write selection and page copy; restores MAIN RAMWR/ALTZP, AUX0 and write protection at end. It executes a handoff stub in ordinary MAIN $0800 to write $C046, release the boot overlay and jump indirectly via the downloaded $FFFC/$FFFD reset vector. The current synthesized 288-byte bootstrap overlays $FEE0–$FFFF during initial CPU reads; reset vector points to $FEE0. This is generated by the FPGA build, never supplied by RP2040. FPGA output prompt is 1ST BOOT - WAIT. On invalid ACK/status/length/header/END, receiver loops with overlay enabled; on truncation it waits for the next byte. No partial transfer can be called success.

## 4. Runtime service

On startup publish only validated immutable generated payload. Register opcode 0x10 in IOMEM. Known opcode receives ACK 0x60, then response status/length, then cursor over byte array. A cursor advance must be associated with exactly one consumed mailbox byte. Keep a pending byte stable across polls; no rewind or retry on ambiguous delivery. Once all data and END consumed, count 57367 bytes including ACK, mark download complete and release service to keyboard. No more bytes until a new valid command. If image invalid, send 0x01 with 00 00 length where safe; no data. A timeout, unexpected reset or partial transmission requires coordinated reset/retry with a fresh cursor at zero (01/02).

## 5. Host and end-to-end validation

Use synthetic source images with boundary markers for offset, order and fill tests and the actual project ROM for parity. Build a reference from rom_backing_init() with no slot firmware initialized; compare entire export and each payload byte against existing rom_download_stream_next(). Do not invoke rom_firmware_init() in this no-slot reference; its intended desktop behavior is to load slot 7. Tests must independently check header positions, record lengths, LC split, absent slot region, untouched slot-3 hole, vector position, final END, exact counts, CRC, reproducibility and error handling. Negative cases: wrong ROM length, corrupted input/header, unknown/duplicate/reserved slot, oversized file, absent input, truncated/mutated stream, failed regeneration with stale artifacts. Verify actual generated C array matches binary. The reference stream and production RP2040 stream must be byte-identical for the same inputs. Simulated CPU consumes actual mailbox stream and writes its own ROM backing; assert no direct preload and verify real SDRAM physical write data/addresses, overlay and downloaded PC. Then continue executing the original ROM to BASIC, using no-slot profile.
