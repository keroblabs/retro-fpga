# FPGA pin mapping — schematic-derived, mating confirmed

Core sheet 2 U5/U6 and daughter sheet 1 J2/J3. Each header uses identical numbered positions for power/ground and I/O: IO7 is **pin 7**, not pin 5; IO60 is pin 60. Ground: 1,2,5,6,61,62. 3.3 V: 3,4. Core VIN: 63,64; daughter NC: 63,64. Owner confirmed 2026-12-16: **U5 mates J3; U6 mates J2; pin 1 matches pin 1 on both connectors.** The package balls below therefore resolve J3 via U5 and J2 via U6. Device marking: `5CEFA5F23I7N` (Quartus device `5CEFA5F23I7`). The initial fit assignments are in [pin_assignments.tcl](../../../quartus/cyclonev/apple_iie/pin_assignments.tcl); they are not yet electrically qualified.

| Header pin | U5 FPGA ball | U6 FPGA ball | J2 use | J3 use |
| ---: | --- | --- | --- | --- |
| 7 | F19 | AB21 | J11 PMOD | RP2040 GPIO0 |
| 8 | F18 | AB20 | J11 PMOD | RP2040 GPIO1 |
| 9 | E19 | Y19 | J11 PMOD | SD DAT1 |
| 10 | D19 | Y20 | J11 PMOD | SD DAT0 |
| 11 | C20 | AA20 | J11 PMOD | SD CLK |
| 12 | B20 | AA19 | J11 PMOD | SD CMD |
| 13 | A20 | W19 | J11 PMOD | SD DAT3 |
| 14 | A19 | V20 | J11 PMOD | SD DAT2 |
| 15 | C19 | AB18 | RP2040 GPIO29 | PHY MDIO |
| 16 | C18 | AB17 | RP2040 GPIO28 | PHY MDC |
| 17 | A18 | U17 | J10 PMOD | PHY TXER |
| 18 | A17 | U16 | J10 PMOD | PHY TXD7 |
| 19 | B18 | R16 | J10 PMOD | PHY TXD6 |
| 20 | B17 | R17 | J10 PMOD | PHY TXD5 |
| 21 | B16 | T15 | J10 PMOD | PHY TXD4 |
| 22 | C16 | R15 | J10 PMOD | PHY TXCLK |
| 23 | C15 | R14 | J10 PMOD | PHY TXD3 |
| 24 | B15 | P14 | J10 PMOD | PHY TXD2 |
| 25 | E15 | AA15 | RP2040 GPIO27 | PHY TXD1 |
| 26 | F15 | AB15 | RP2040 GPIO26 | PHY PHYRSTB |
| 27 | A15 | T13 | RP2040 GPIO23 | PHY TXD0 |
| 28 | A14 | T12 | RP2040 GPIO22 | PHY TXEN |
| 29 | B13 | R11 | RP2040 GPIO21 | PHY GTX_CLK |
| 30 | A13 | R10 | RP2040 GPIO20 | PHY CRS |
| 31 | B12 | AA13 | RP2040 GPIO15 | PHY COL |
| 32 | A12 | AA14 | RP2040 GPIO14 | PHY RXER |
| 33 | G15 | Y15 | RP2040 GPIO13 | PHY RXD7 |
| 34 | F14 | Y14 | RP2040 GPIO12 | PHY RXD6 |
| 35 | H13 | AB12 | RP2040 GPIO11 | PHY RXD5 |
| 36 | G13 | AB13 | RP2040 GPIO10 | PHY RXD4 |
| 37 | D12 | AB11 | RP2040 GPIO9 | PHY RXCLK |
| 38 | E12 | AB10 | RP2040 GPIO8 | PHY RXD3 |
| 39 | H11 | V10 | RP2040 GPIO7 | PHY RXD2 |
| 40 | G12 | V9 | RP2040 GPIO6 | PHY RXD1 |
| 41 | A10 | U12 | RP2040 GPIO5 | PHY RXD0 |
| 42 | A9 | U11 | RP2040 GPIO4 | PHY RXDV |
| 43 | J9 | R9 | RP2040 GPIO3 | VGA VSYNC |
| 44 | H9 | T10 | RP2040 GPIO2 | VGA HSYNC |
| 45 | E9 | T8 | JP1 expansion | VGA B3 |
| 46 | D9 | T7 | JP1 expansion | VGA B4 |
| 47 | H8 | N8 | JP1 expansion | VGA B1 |
| 48 | G8 | P8 | JP1 expansion | VGA B2 |
| 49 | L7 | M7 | JP1 expansion | VGA B0 |
| 50 | K7 | M6 | JP1 expansion | VGA G4 |
| 51 | J7 | N6 | JP1 expansion | VGA G5 |
| 52 | J8 | P6 | JP1 expansion | VGA G2 |
| 53 | A8 | R5 | JP1 expansion | VGA G3 |
| 54 | A7 | R6 | JP1 expansion | VGA G1 |
| 55 | B6 | AB8 | JP1 expansion | VGA G0 |
| 56 | B7 | AA8 | JP1 expansion | VGA R3 |
| 57 | C6 | AB7 | JP1 expansion | VGA R4 |
| 58 | D6 | AA7 | JP1 expansion | VGA R1 |
| 59 | A5 | AB5 | JP1 expansion | VGA R2 |
| 60 | B5 | AB6 | JP1 expansion | VGA R0 |

## Independent core signals

50 MHz oscillator M9; LED_D1 V19, LED_D2 T20 (active low per core sheet 4); KEY1 J17, KEY2 E16 (active low; core sheets 3–4). SDRAM not carried on headers; see [SDRAM](sdram-interface.md). JTAG/configuration dedicated circuitry on sheet 4.

## Release gate

Device marking and physical mating are confirmed by the owner. The first-fit QSF pins have been assigned directly from the two schematic drawings. Review the effective Quartus pin report and I/O standards, then run independent walking-bit/loopback and colour ramp, SD identification and MDIO reads. Unused pins remain input tri-stated. Physical timing and peripheral qualification remain open.

## Fitter follow-up — 2026-12-16

Analysis and synthesis completed; physical fitting then rejected R20. The official [5CEFA5 F23 package pin information](https://cdrdv2-public.intel.com/775393/5cefa5.pdf) identifies R20 as VREFB5AN0, not I/O. Re-examining the actual arrows and their horizontal wires in U1D resolves four shifted labels: BA0 P19, BA1 P18, RAS P16, SD_NCS0 P17. All 59 direct core signals (clock, reset and SDRAM) were rechecked against the symbol rows; the 108 U5/U6 I/O header entries were independently checked against the numbered connector rows and were unchanged. The daughterboard assignments remain unchanged. All 90 corrected assignments are members of the independent [F23 package I/O whitelist](5cefa5f23-io-pins.txt), which now gates the preflight. Dual-purpose configuration pins must still be checked against the effective Quartus configuration and pin report. No bitstream or physical timing approval is implied.
