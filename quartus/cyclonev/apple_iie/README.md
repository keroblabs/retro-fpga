# Apple IIe — QMTECH Cyclone V first fit (Phase 7)

This board-specific Quartus project instantiates the Phase 6D hardware CPU subsystem with the direct FPGA SD controller. Owner confirmed 2026-12-16: **5CEFA5F23I7N** (Quartus device name **5CEFA5F23I7**), core U5→DB J3, U6→J2, pin 1→pin 1. Source documents: [core V02](../../../docs/hardware/qmtech-cyclone-v/schematics/core-board-v02.pdf), [DB V05](../../../docs/hardware/qmtech-cyclone-v/schematics/daughterboard-v05.pdf). The attached originals matched the registered SHA-256 checksums.

## Build from the development Cup

After pulling this commit, from the repository root:

```sh
python3 tests/test_apple_iie_quartus.py
bash scripts/build-cyclonev.sh apple_iie 5CEFA5F23I7
```

The second command uses the existing synthesis Cup workflow and returns real Quartus map/fit/asm/STA logs, pin report, source checksums, SOF and converted RBF on success. It does **not** program the FPGA. The helper includes the four QSF-declared SD sources even before they are staged, and stops locally if one is missing. If Quartus fails, the output gives the local diagnostics directory. See [remote build workflow](../../../docs/remote-cyclonev-build.md).

Initial clock is 50.35 MHz, CAS 2, SDRAM grade 6, refresh 7812 ns. A single top-level QSF parameter `CLOCK_HZ` selects both the Altera fractional-N PLL output and the integrated core timing. After low-speed validation, change `set_parameter -name CLOCK_HZ 50350000` in apple_iie.qsf to 100700000 and rebuild. Do not change core dividers or create an independent video clock. The chosen frequency is nominal: check Quartus PLL report and actual clock. VGA pixel cadence is 25.175 MHz via CE at both rates.

## Active board wiring

[pin_assignments.tcl](pin_assignments.tcl) is the single source of active QSF package pin assignments, including all 32 DQ, 13 address, 4 DQM, 2 bank, 6 SDRAM command/clock pins, full RGB565/sync, both SPI links, and cassette/speaker/annunciators. [Full header map](../../../docs/hardware/qmtech-cyclone-v/fpga-pin-mapping.md) records unassigned physical pins.

| Signal | Connector / net | FPGA ball |
| --- | --- | --- |
| 50 MHz reference | Core oscillator | M9 |
| KEY1 reset (active low) | Core SW1 | J17 |
| KEY1_RP2040_N (active low) | RP GPIO3, J2_IO43 / U6 pin 43 | R9 |
| SDRAM clock | SDCLK0 | G18 |
| SPI MISO | RP GPIO4, J2_IO42 | U11 |
| SPI CSn | RP GPIO5, J2_IO41 | U12 |
| SPI SCK | RP GPIO6, J2_IO40 | V9 |
| SPI MOSI | RP GPIO7, J2_IO39 | V10 |
| CAS_IN | JP1 pin 3, J2_IO60, R63 pull-up | AB6 |
| CAS_OUT | JP1 pin 5, J2_IO58 | AA7 |
| SPK_OUT | JP1 pin 6, J2_IO57 | AB7 |
| AN0 | JP1 pin 7, J2_IO56 | AA8 |
| AN1 | JP1 pin 8, J2_IO55 | AB8 |
| AN2 | JP1 pin 9, J2_IO54 | R6 |
| AN3 | JP1 pin 10, J2_IO53 | R5 |
| PHY reset (park low) | J3_IO26 | F15 |
| SD DAT0 (MISO) | J3_IO10 | D19 |
| SD card clock | J3_IO11 | C20 |
| SD CMD (MOSI) | J3_IO12 | B20 |
| SD DAT3 (CS_N) | J3_IO13 | A20 |

JP1 pin 4 (J2_IO59, AB5) also has a 4.7 kΩ pull-up; reserve it for a future input. JP1 pin 1 is 3.3 V, pin 2 ground. All logic pins are 3.3 V; no direct 5 V cassette/speaker load. Use suitable external interfacing for analog cassette/audio and powered devices. This is not an external analog circuit design.

Interrupts IRQ/NMI/ABORT active low are tied inactive until future RP2040 firmware support. The RP2040 SPI CS has a fallback FPGA weak pull-up; RP firmware establishes idle and uses PIO to preserve the full legacy frame. The PHY is held in reset. SD DAT1/2 remain unused and tri-stated; the active SD pins are driven by the FPGA controller, with no RP2040 bridge. See [microSD wiring and timing](../../../docs/hardware/qmtech-cyclone-v/sd-card-interface.md).

Either KEY1 or KEY1_RP2040_N asserts PLL and Apple reset. Loss of PLL lock also asserts Apple reset. Apple reset releases on the fourth system edge after both inputs are high and the PLL is locked; the core then performs its own SDRAM startup. The FPGA reset input does not pull against GPIO3's reset-default pull-down. The SDRAM output clock uses ALTDDIO_OUT high on rising and low on falling, not an inverted clock. RGB444 bits replicate into RGB565; black during blanking/reset.

## First-fit constraints and gates

The SDC derives PLL clocks, selects the board PLL's `PLL_OUTPUT_COUNTER|divclk` output (not its internal fractional VCO clock), checks its achieved period, and uses that actual output as the generated same-phase SDRAM clock source and reuses the qualified Winbond I/O delay equations. For first-fit exploration only, use explicit provisional 0–2 ns one-way trace bounds for clock, command and DQ plus 0.5 ns additional margin on top of TimeQuest-derived clock uncertainty. These are **not** measured board data; replace with justified bounds before timing sign-off. No SDRAM DQ/clock false paths. External asynchronous inputs are cut only at the board interface and feed the synchronizers. Outputs for VGA/peripherals/MISO have an internal propagation budget, not a completed external SPI timing specification.

Run static source/pin/QSF tests and existing SDC tests before first fit. On real Quartus check:
- effective full part, pin conflicts, pin report against schematic, I/O bank voltages/standards, actual drive/slew, unused pin states;
- actual PLL frequency/lock and DDIO external clock placement, no synthesis of logic-derived clock;
- all setup, hold, recovery/removal, unconstrained path and clock-transfer reports, especially SDRAM DQ and PLL lock/reset release;
- both initialized ROMs (288-byte boot and character map), cache/line buffer RAM inference, CPU logic, fit utilization and warnings.

First fit is not authorization to program. Retain real fit/STA reports and review pin assignments and SDRAM/SD timing before JTAG SRAM bring-up. Test PLL/reset, SDRAM, VGA and SD before persistent flash. After reset release, expect VGA sync and `1ST BOOT - WAIT`, then Applesoft with the default no-slot RP2040 build or drive 1 ProDOS boot with the [slot-ROM build](../../../rp2040/README.md#direct-sd-boot) and [prepared media](../../../rtl/apple_fpga/rtl_fpga/sdcard/sdcard-fedora.md). No VGA sync while GPIO3 or KEY1 holds reset is expected.

The first fitter rejected the erroneous R20 assignment. The command/bank pin group was corrected after an independent [pin audit](../../../docs/hardware/qmtech-cyclone-v/fpga-pin-mapping.md). The SDC then required two fixes: select only the PLL's divided output (not its VCO), and apply the 0.5 ns additive SDRAM margin with explicit `-from` and `-to` clock collections. The mock checks these TimeQuest signatures and clock-selection failure cases; it is not real timing verification.

**Automatic-reset fit:** Quartus Prime Lite 25.1 compiled the default profile and reported a 19.859 ns PLL period. The pin report confirms KEY1 at J17 and KEY1_RP2040_N at R9. Reported setup and hold slack remained positive under the provisional constraints; external SPI timing (including MISO's default drive strength and slew) and KEY1-free startup still need the [Tray verification](../../../docs/rp2040-firmware/05-verification-bringup.md#gates-ef--physical-board-sequence).

**Direct SD fit:** at the nominal 50.35 MHz profile with fitter seed 2,
Quartus 25.1 confirmed A20/B20/C20/D19 and reported worst setup/hold slack
of +0.324/+0.145 ns. A targeted slow-model report found +1.903 ns on the
three SD outputs and +2.781 ns from DAT0 under the provisional FPGA leg
constraints. This does not qualify the external card or authorize programming.
