# Apple IIe — QMTECH Cyclone V first fit (Phase 7)

This board-specific Quartus project instantiates the accepted Phase 6D hardware CPU subsystem without changing its logic. Owner confirmed 2026-12-16: **5CEFA5F23I7N** (Quartus device name **5CEFA5F23I7**), core U5→DB J3, U6→J2, pin 1→pin 1. Source documents: [core V02](../../../docs/hardware/qmtech-cyclone-v/schematics/core-board-v02.pdf), [DB V05](../../../docs/hardware/qmtech-cyclone-v/schematics/daughterboard-v05.pdf). The attached originals matched the registered SHA-256 checksums.

## Build from the development Cup

After pulling this commit, from the repository root:

```sh
python3 tests/test_apple_iie_quartus.py
bash scripts/build-cyclonev.sh apple_iie 5CEFA5F23I7
```

The second command uses the existing synthesis Cup workflow and returns real Quartus map/fit/asm/STA logs, pin report, source checksums, SOF and converted RBF on success. It does **not** program the FPGA. If Quartus fails, the output gives the local diagnostics directory. See [remote build workflow](../../../docs/remote-cyclonev-build.md).

Initial clock is 50.35 MHz, CAS 2, SDRAM grade 6, refresh 7812 ns. A single top-level QSF parameter `CLOCK_HZ` selects both the Altera fractional-N PLL output and the integrated core timing. After low-speed validation, change `set_parameter -name CLOCK_HZ 50350000` in apple_iie.qsf to 100700000 and rebuild. Do not change core dividers or create an independent video clock. The chosen frequency is nominal: check Quartus PLL report and actual clock. VGA pixel cadence is 25.175 MHz via CE at both rates.

## Active board wiring

[pin_assignments.tcl](pin_assignments.tcl) is the single source of active QSF package pin assignments, including all 32 DQ, 13 address, 4 DQM, 2 bank, 6 SDRAM command/clock pins, full RGB565/sync, RP2040 SPI, cassette/speaker/annunciators and parked peripheral controls. [Full header map](../../../docs/hardware/qmtech-cyclone-v/fpga-pin-mapping.md) records unassigned physical pins.

| Signal | Connector / net | FPGA ball |
| --- | --- | --- |
| 50 MHz reference | Core oscillator | M9 |
| KEY1 reset (active low) | Core SW1 | J17 |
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
| SD card clock (park low) | J3_IO11 | C20 |

JP1 pin 4 (J2_IO59, AB5) also has a 4.7 kΩ pull-up; reserve it for a future input. JP1 pin 1 is 3.3 V, pin 2 ground. All logic pins are 3.3 V; no direct 5 V cassette/speaker load. Use suitable external interfacing for analog cassette/audio and powered devices. This is not an external analog circuit design.

Interrupts IRQ/NMI/ABORT active low are tied inactive until future RP2040 firmware support. SPI CS has a fallback FPGA weak pull-up; RP firmware must establish its idle state; select manual GPIO5 CS when required to preserve the full legacy frame. All other unused pins are tri-stated. No Ethernet MAC, SD card bridge, LEDs, RP debug or other GPIO functions added. The PHY is held in reset and SD clock held low; pulled-up card CMD/DAT lines remain undriven.

KEY1 also asserts the PLL's active-high reset, so a button press can recover PLL lock. Core reset asserts on KEY1 or loss of PLL lock and releases after four system edges; the verified core then performs its own SDRAM startup and CPU-ready sequencing. The SDRAM output clock uses ALTDDIO_OUT high on rising and low on falling, not an inverted clock. RGB444 bits replicate into RGB565; black during blanking/reset.

## First-fit constraints and gates

The SDC derives PLL clocks, selects the board PLL's `PLL_OUTPUT_COUNTER|divclk` output (not its internal fractional VCO clock), checks its achieved period, and uses that actual output as the generated same-phase SDRAM clock source and reuses the qualified Winbond I/O delay equations. For first-fit exploration only, use explicit provisional 0–2 ns one-way trace bounds for clock, command and DQ plus 0.5 ns additional margin on top of TimeQuest-derived clock uncertainty. These are **not** measured board data; replace with justified bounds before timing sign-off. No SDRAM DQ/clock false paths. External asynchronous inputs are cut only at the board interface and feed the synchronizers. Outputs for VGA/peripherals/MISO have an internal propagation budget, not a completed external SPI timing specification.

Run static source/pin/QSF tests and existing SDC tests before first fit. On real Quartus check:
- effective full part, pin conflicts, pin report against schematic, I/O bank voltages/standards, actual drive/slew, unused pin states;
- actual PLL frequency/lock and DDIO external clock placement, no synthesis of logic-derived clock;
- all setup, hold, recovery/removal, unconstrained path and clock-transfer reports, especially SDRAM DQ and PLL lock/reset release;
- both initialized ROMs (256-byte boot and character map), cache/line buffer RAM inference, CPU logic, fit utilization and warnings.

First fit is not authorization to program. Retain real fit/STA reports and review pin assignments and justified SDRAM timing before JTAG SRAM bring-up. Test PLL/reset, SDRAM and VGA before persistent flash. Expected standalone cold boot with RP2040 inactive: VGA sync, boot text `1ST BOOT - WAIT` and polling the IOMEM boot interface; real SDRAM power-on background is not guaranteed to be blank.

**Validation status:** the owner reports that Quartus analysis and synthesis passed; the first fitter attempt rejected the erroneous R20 assignment. The command/bank pin group was corrected following a full independent pin audit (see [hardware reference](../../../docs/hardware/qmtech-cyclone-v/fpga-pin-mapping.md)). The next fitter run completed periphery placement, but `derive_pll_clocks` returned both the internal VCO and divided output. The SDC now selects only the board PLL's divided output and rejects absent or ambiguous matches. The mock covers both profiles, the actual slow-profile ratio and hierarchy reported by Quartus, and invalid/missing/duplicate output clocks. The subsequent fitter run selected the intended divided output (19.859 ns), then exposed an invalid positional argument in the shared SDRAM uncertainty command. The helper now applies a 0.5 ns additive margin via explicit `-from` and `-to` clock collections and rejects a missing clock. The common test mock checks the project-specific TimeQuest command signatures and captures all constraints; static tests are not real netlist or timing verification. Corrected pinout, structural-net, package legality, and SDC preflight pass; real fitting is pending. The development workspace has no Quartus executable and cannot resolve the synthesis Cup alias; execute the remote build above. No physical board tests or timing closure claimed.
