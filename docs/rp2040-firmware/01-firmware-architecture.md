# 01 — Firmware architecture and implementation sequence

## Baseline and requirements

Use the native Pico SDK 2.2.0 (pinned commit in [RP2040 workflow](../rp2040-workflow.md)), Arm GNU C11, the existing qmtech_rp2040 board definition and no_flash ELF target. Keep the application build standalone: the desktop emulator, XA compiler, host_common, C++ Verilator, filesystem drivers and TimaOS must not enter target dependencies. The desktop emulator is the reference and the Verilator harness the test instrument, not a runtime dependency.

The board's existing heartbeat runs on core 0, GPIO25. Preserve the post-SDK timer workaround clearing TIMER_DBGPAUSE_DBG1_BITS; it allows the timer to progress if core 1 remains halted under SWD. No core 1 launch. No USB stdio, no USB host stack on RP2040 in this stage. The external Hobbytronics board owns USB enumeration and keyboard decoding; RP2040 receives its ASCII via a qualified serial interface. Do not drive unused FPGA pins.

Physical FPGA ownership: CPU, IOMEM latches, memory mapping, bootstrap, timing, paddles and keyboard strobe are RTL. RP2040 owns the SPI master, command service, ROM source bytes, keyboard input queue and initial paddle/button values. Apple CPU requests data from RP2040; it writes the downloaded bytes through the actual MMU. RP2040 must not load SDRAM via DMA or preload FPGA ROM backing.

## Proposed code organization

Keep existing `rp2040/CMakeLists.txt`, `boards/qmtech_rp2040.h`, `source/main.c` and working target name `rp2040_bringup` initially, so SRAM-loading instructions remain valid. Add small modules, not a monolithic main. The names below are implementation targets, not files already present.

| Proposed file(s) relative to rp2040/ | Responsibility |
| --- | --- |
| source/main.c, board_rp2040.c/.h | SDK startup, safe pin initialization, timer fix, UART peripheral, LED; call portable application |
| source/spi_bitbang.c/.h | Single frame transaction; injected GPIO/time operations for portable tests; no Pico-specific headers in protocol algorithm |
| source/iomem.c/.h | Flag polling, exclusive command ownership, ACK/errors, request/response progression, timeouts |
| source/rom_download.c/.h | Command 0x10, initialized immutable stream, cursor, envelope |
| source/keyboard.c/.h | ASCII normalization and bounded queue, keyboard mailbox service |
| source/paddles.c/.h | Initialize four exact settings and buttons; fixed values, no ADC |
| source/app.c/.h | Cooperative scheduler and boot status, source-independent diagnostics |
| tools/prepare_rom.py | Host-only ROM gatherer, deterministic image and stream generation |
| tests/ | Host CMake/CTest and Python tests, synthetic backend plus Verilator adapter |
| build/generated/ | Generated ROM byte array, manifest and binary artifacts; ignored, explicit build dependency |

Keep protocol constants in one common firmware header. Use fixed-width C types, explicit masks and bounded indices. Public operations return meaningful success/failure/available states. A blocking bitbang frame is acceptable at this rate, but no blocking wait for Apple to consume a byte. Use a portable `service_step(now_us)` style scheduler with real deadlines rather than emulator service-call counts. The `now_us` source on hardware is the Pico SDK monotonic timer; on test it is simulated time advanced with the pin model. No dynamic allocation required. Stream from a single const byte array; do not allocate 128 KiB backing plus six slot buffers plus a second full response on target. Keep a documented RAM/stack budget and inspect the final ELF map.

## Reuse and adaptation

Reference `emulators/apple_iie/emulator/onboard/`:
- `spi_controller.c/.h` and `emulators/apple_iie/cpld/rtl_spi_slave.cpp`: request/response serialization, flags and exact wire transaction. The FPGA driver itself must be new GPIO code.
- `iomem_controller.c/.h`: state machine, 0x60 ACK, unknown opcode 0x55, per-byte flow control, finite active-phase error handling. Preserve semantics, replace desktop queue/time dependencies.
- `rom_download_controller.c/.h`, `rom_download_stream.c/.h`, `rom_backing.c/.h`: exact stream and controller/source layout. Do not invoke `rom_firmware_init()` unchanged (it assembles slot 7).
- `keyboard_controller.c/.h`: one byte at a time, wait for keyboard pending flag to clear before another. Replace the desktop input driver with qualified serial input.

Use these algorithms with plain C interfaces and minimal adaptation; do not fork a full emulator. Prefer simple synchronous frame execution from one cooperative caller over replicating the desktop SPI transaction queue. Do not add completion semantics different from the pin ABI.

## Initialization and runtime

1. SDK startup on RP2040: apply timer workaround. Set output latches before output directions: CS high, SCK low, MOSI low, MISO input. Configure GPIO25 LED and verify timer. Leave all other GPIO inputs except confirmed UART pins.
2. Validate generated ROM metadata (length, format, CRC or equivalent against build manifest; build-time hash required), initialize diagnostics, empty keyboard queue, reset IOMEM state, initialize UART RX if electrically verified. No SPI writes until board is ready. FPGA boot may already be waiting; no separate IRQ/reset/ready link exists. FPGA KEY1 is operator-controlled.
3. Establish SPI idle and status polls. If FPGA not yet configured/ready, do not assume constant MISO proves anything; require plausible poll plus an actual BOOT_DOWNLOAD request for end-to-end confirmation. Never write on an unqualified electrical interface.
4. Initialize PDL0..3 and three button bits, spaced by valid SPI frames, before acknowledging BOOT_DOWNLOAD. No UART forwarding before pad initialization. This ordering allows the boot request to remain pending while the RP2040 sets fixed values; none of these selector writes consumes it.
5. Poll IOMEM; accept opcode 0x10 only and stream reply through the single-byte mailbox. All output uses clear-before-write and consumption checks. The service yields between frames; drain UART into a bounded queue or suppress boot-time typing (explicit policy: do not forward until boot stream completely consumed). Flush pre-BASIC characters at boot completion rather than auto-type anything. Continue processing while Apple is running.
6. After final END consumption, mark DOWNLOAD_COMPLETE (not BASIC_OK: firmware cannot see the CPU PC). Service keyboard, continue idle mailbox polling, handle unknown commands with 0x55. Only the VGA/manual test proves BASIC reached. Heartbeat is nonblocking; diagnostics must not slow per-frame protocol timing.
7. On timeout, invalid image, ambiguous transfer or restart while transfer active: latch FAULT, return SPI to idle, stop service transmission (status diagnostic only if known safe). No silent retry, no blind frame replay. Reset both ends together and start from the beginning. Reset behavior below.

Use a single SPI owner. IOMEM download takes priority; keyboard cannot overwrite a pending key. Do not block waiting indefinitely for Apple keyboard consumption; backpressure is normal during BASIC computation. A scheduler pass handles at most a bounded number of frames and drains UART. Avoid printf inside bit clock loops. Keep firmware's diagnostics structured and accessible from SWD even when UART RX is dedicated to the keyboard; optional debug TX only if separately and safely wired. Counters: state, stage, last selector, last status, command, ACK, bytes accepted/consumed, maximum byte latency, frame count, UART input/drop/overrun counts, last error, image ID/hash prefix.

## Reset and failure policy

FPGA KEY1 resets PLL and Apple/FPGA SPI state, enables boot overlay, and resets paddle registers to RTL defaults (not necessarily our intended values). RP2040 RUN/SWD reset is independent. No reset/ready signal between processors. Polling alone cannot distinguish every independent FPGA reset from legitimate mailbox progression; never claim automatic resync. For development, reset/reload RP2040 and reset FPGA in a coordinated new attempt, ensuring RP2040 bus remains idle through FPGA reset and initializes paddles before servicing the next request. If a reset occurs midstream, abort and repeat from byte zero with both endpoints reset; do not permit a previous stream suffix to reach a new loader. Use a fresh attempt counter and log outcome. FPGA can be left at its waiting prompt while the RP2040 image is built/loaded.

## Implementation order

- A: strict host gatherer, deterministic tests and generated artifact build dependencies (03).
- B: GPIO frame algorithm and abstract time operations, native tests; run actual frame sequence against actual RTL. Establish one conservative rate (02).
- C1: IOMEM/ROM producer, negative paths and first full integrated CPU boot; assert exact transfer, actual SDRAM writes, handoff and ROM execution (03, 05).
- C2: paddle writes, UART parser and keyboard mailbox; use actual BASIC via simulated keyboard input with full FPGA CPU to derive reference results (04, 05).
- D: build native target, inspect warnings, map, SRAM-only ELF. Ensure baseline build and programming scripts are unaffected.
- E/F: staged operator tests from document 05. No persistent programming.

No new peripheral opcodes, no DMA, no hardware SPI optimization. Performance improvements belong after stable BASIC operation.
