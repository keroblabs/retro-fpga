# Apple IIe FPGA — RP2040 firmware implementation plan

**Working branch:** `apple-iie-rp2040-work` (integration baseline: `apple-iie-fpga`).
**Planning baseline:** `1062b80adef3b4ac860d8a0dd8146ae7217f2bb1`, 2026-12-16.
**Status:** firmware implemented and host/simulation verified. On Tray, the owner confirmed boot, Hobbytronics keyboard input, `PRINT 2+3` and all four `PDL()` commands using the GPIO18 SRAM build. Exact physical paddle readings were not reported. See the [verification record](05-verification-bringup.md#acceptance-record) and [RP2040 build instructions](../../rp2040/README.md).

**SD follow-up:** the no-slot gates below are the original baseline. The
[optional slot-7 build](../../rp2040/README.md#direct-sd-boot) downloads a
ProDOS ROM in the same envelope. The Apple CPU accesses SD directly through
the FPGA; the RP2040 still does not serve disk requests.

**USB hub/gamepad follow-up (E1–E4):** see [native USB input](04-keyboard-paddles.md#native-usb-input)
for the current USB host, F310 and mouse-report design. The original fixed
paddle values below are historical; the current firmware initializes all
four to 128 and updates them from the gamepad. The existing FPGA ABI is
unchanged. The native callback and service tests are separate from hardware
acceptance.

## 1. Objective

Make the QMTECH Cyclone V Apple IIe boot from its own FPGA bootstrap PROM, obtain the Apple IIe system ROM from the RP2040 via the existing SPI/IOMEM protocol, execute the downloaded Apple ROM, and reach an interactive Applesoft BASIC prompt on the VGA monitor. Marcio must be able to type BASIC commands on the physical USB keyboard attached to the Hobbytronics USB host and obtain the four paddle readings himself.

Original baseline firmware paddle settings were PDL0=128, PDL1=128, PDL2=200, PDL3=100. These are exact register settings, not a guarantee that the original ROM's time-counting PDL() routine returns the same numbers. Record the reference BASIC results in simulation before the hardware test (see document 04).

No slot 7 firmware, HDD command handlers, disk image, SD, Ethernet, mouse, RTC, Apple interrupt support, TinyUSB, multicore startup or TimaOS in this milestone. The startup follow-up adds GPIO3 FPGA reset and 2 MHz SPI on PIO1; optional GPIO18 keyboard RX stays on PIO0. Nothing in the ROM stream may require slot 7 to boot. Other external slots also start empty; future slots are gathered by the host tooling without changing the boot envelope.

The existing FPGA RTL is the contract. No changes to the Apple MMU/IOU/SPI/CPU/SDRAM/boot PROM are proposed. If a test exposes a hardware defect, stop, reproduce it at the relevant RTL boundary, and review an explicit correction separately. Do not hide RTL problems in firmware or in a simulated FPGA.

## 2. Documents

| Document | Responsibility |
| --- | --- |
| [01 — Firmware architecture and implementation sequence](01-firmware-architecture.md) | Firmware layers, source layout, runtime, initialization, stages, diagnostic state and failure handling |
| [02 — SPI and IOMEM](02-spi-iomem.md) | Pinout, exact 5+13+1-clock framing, bitrate, registers, mailbox handshakes, timing and faults |
| [03 — Apple ROM preparation and download](03-rom-preparation-download.md) | Host tooling, source assets, six required records, no-slot-7 image, runtime producer and bootstrap handoff |
| [04 — Hobbytronics keyboard and paddles](04-keyboard-paddles.md) | External USB host, UART qualification, input translation, mailbox forwarding, fixed paddle programming and BASIC acceptance |
| [05 — Testing and physical bring-up](05-verification-bringup.md) | Unit tests, pin-level Verilator testing with production firmware, build inspection, staged SRAM load, operator test and evidence |

Existing references: [RP2040 workflow](../rp2040-workflow.md), [Cyclone V workflow](../cyclone-v-workflow.md), [board interface](../hardware/qmtech-cyclone-v/rp2040-interface.md), [Apple system RTL](../../rtl/apple_fpga/rtl_fpga/apple_system/README.md), [Phase 6D integration acceptance](../../rtl/apple_fpga/rtl_fpga/INTEGRATION_VERIFICATION.md).

## 3. Integration gates

| Gate | Deliverable | Pass condition |
| --- | --- | --- |
| A | Host ROM preparation | Deterministic image and exact fixed download stream, no slot 7; host tests pass |
| B | Transport | The assembled PIO waveform obeys the FPGA wire ABI; pin-model mailbox/paddle tests pass at both master-clock profiles |
| C | RP2040 service | Same C implementation and generated ROM drive actual FPGA CPU/RTL in simulation, no preload; production ROM entry and interactive BASIC proven |
| D | Target build and passive checks | SRAM-only ELF, preserved timer workaround, known bitstream, board wiring and clock qualification |
| E | Physical bootstrap | Actual SPI/IOMEM download and VGA BASIC prompt |
| F | Owner acceptance | Hobbytronics keyboard types arithmetic and all four PDL commands; values compared with simulated reference |

Gates are cumulative. A/B and local keyboard tests can be implemented independently but a failing gate must not be bypassed with a faster SPI clock, changing the bootstrap or injecting data directly into Apple memory.

Use the existing SRAM programming workflows; no configuration flash or RP2040 flash write is authorized. A successful Quartus build does not by itself mean the bitstream is cleared for physical use. Persistent release and peripheral expansion are later work.
