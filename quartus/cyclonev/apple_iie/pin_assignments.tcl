# Core V02 sheets 2/3/4, DB V05 sheet 1.
# Owner confirmed 2026-12-16: U5 -> J3, U6 -> J2; pin 1 to pin 1.
# Pin order is numerical connector numbering, not a compressed I/O index.
# All remaining physical pins stay tri-stated pending peripheral assignment.
# Core sheet 2 oscillator
set_location_assignment PIN_M9 -to {CLK_50M}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {CLK_50M}
# Core KEY1, active low (sheets 3-4)
set_location_assignment PIN_J17 -to {KEY1_N}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {KEY1_N}
# Core D0
set_location_assignment PIN_AA22 -to {SD_data[0]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[0]}
# Core D1
set_location_assignment PIN_AB22 -to {SD_data[1]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[1]}
# Core D2
set_location_assignment PIN_Y22 -to {SD_data[2]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[2]}
# Core D3
set_location_assignment PIN_Y21 -to {SD_data[3]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[3]}
# Core D4
set_location_assignment PIN_W22 -to {SD_data[4]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[4]}
# Core D5
set_location_assignment PIN_W21 -to {SD_data[5]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[5]}
# Core D6
set_location_assignment PIN_V21 -to {SD_data[6]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[6]}
# Core D7
set_location_assignment PIN_U22 -to {SD_data[7]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[7]}
# Core D8
set_location_assignment PIN_M21 -to {SD_data[8]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[8]}
# Core D9
set_location_assignment PIN_M22 -to {SD_data[9]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[9]}
# Core D10
set_location_assignment PIN_T22 -to {SD_data[10]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[10]}
# Core D11
set_location_assignment PIN_R21 -to {SD_data[11]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[11]}
# Core D12
set_location_assignment PIN_R22 -to {SD_data[12]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[12]}
# Core D13
set_location_assignment PIN_P22 -to {SD_data[13]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[13]}
# Core D14
set_location_assignment PIN_N20 -to {SD_data[14]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[14]}
# Core D15
set_location_assignment PIN_N21 -to {SD_data[15]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[15]}
# Core D16
set_location_assignment PIN_K22 -to {SD_data[16]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[16]}
# Core D17
set_location_assignment PIN_K21 -to {SD_data[17]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[17]}
# Core D18
set_location_assignment PIN_J22 -to {SD_data[18]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[18]}
# Core D19
set_location_assignment PIN_J21 -to {SD_data[19]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[19]}
# Core D20
set_location_assignment PIN_H21 -to {SD_data[20]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[20]}
# Core D21
set_location_assignment PIN_G22 -to {SD_data[21]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[21]}
# Core D22
set_location_assignment PIN_G21 -to {SD_data[22]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[22]}
# Core D23
set_location_assignment PIN_F22 -to {SD_data[23]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[23]}
# Core D24
set_location_assignment PIN_E22 -to {SD_data[24]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[24]}
# Core D25
set_location_assignment PIN_E20 -to {SD_data[25]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[25]}
# Core D26
set_location_assignment PIN_D22 -to {SD_data[26]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[26]}
# Core D27
set_location_assignment PIN_D21 -to {SD_data[27]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[27]}
# Core D28
set_location_assignment PIN_C21 -to {SD_data[28]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[28]}
# Core D29
set_location_assignment PIN_B22 -to {SD_data[29]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[29]}
# Core D30
set_location_assignment PIN_A22 -to {SD_data[30]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[30]}
# Core D31
set_location_assignment PIN_B21 -to {SD_data[31]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_data[31]}
# Core A0
set_location_assignment PIN_M18 -to {SD_addr[0]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_addr[0]}
# Core A1
set_location_assignment PIN_M20 -to {SD_addr[1]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_addr[1]}
# Core A2
set_location_assignment PIN_M16 -to {SD_addr[2]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_addr[2]}
# Core A3
set_location_assignment PIN_L17 -to {SD_addr[3]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_addr[3]}
# Core A4
set_location_assignment PIN_L19 -to {SD_addr[4]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_addr[4]}
# Core A5
set_location_assignment PIN_L18 -to {SD_addr[5]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_addr[5]}
# Core A6
set_location_assignment PIN_K16 -to {SD_addr[6]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_addr[6]}
# Core A7
set_location_assignment PIN_K17 -to {SD_addr[7]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_addr[7]}
# Core A8
set_location_assignment PIN_J18 -to {SD_addr[8]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_addr[8]}
# Core A9
set_location_assignment PIN_J19 -to {SD_addr[9]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_addr[9]}
# Core A10
set_location_assignment PIN_N19 -to {SD_addr[10]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_addr[10]}
# Core A11
set_location_assignment PIN_H18 -to {SD_addr[11]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_addr[11]}
# Core A12
set_location_assignment PIN_H20 -to {SD_addr[12]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_addr[12]}
# Core DQM0
set_location_assignment PIN_U21 -to {SD_dqm[0]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_dqm[0]}
# Core DQM1
set_location_assignment PIN_L22 -to {SD_dqm[1]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_dqm[1]}
# Core DQM2
set_location_assignment PIN_K20 -to {SD_dqm[2]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_dqm[2]}
# Core DQM3
set_location_assignment PIN_E21 -to {SD_dqm[3]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_dqm[3]}
# Core U1D sheet 2: follow arrow wire, not arrow text baseline.
# R20 is VREFB5AN0, grounded on this board; never assign it.
# Core BA0
set_location_assignment PIN_P19 -to {SD_ba[0]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_ba[0]}
# Core BA1
set_location_assignment PIN_P18 -to {SD_ba[1]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_ba[1]}
# Core SD_NCS0
set_location_assignment PIN_P17 -to {SD_cs}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_cs}
# Core SDWE
set_location_assignment PIN_U20 -to {SD_we}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_we}
# Core RAS
set_location_assignment PIN_P16 -to {SD_ras}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_ras}
# Core CAS
set_location_assignment PIN_T19 -to {SD_cas}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_cas}
# Core SDCKE0
set_location_assignment PIN_G17 -to {SD_cke}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_cke}
# Core SDCLK0
set_location_assignment PIN_G18 -to {SD_clk}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_clk}
# VGA red bit 0
set_location_assignment PIN_B5 -to {VGA_R[0]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_R[0]}
# VGA red bit 1
set_location_assignment PIN_D6 -to {VGA_R[1]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_R[1]}
# VGA red bit 2
set_location_assignment PIN_A5 -to {VGA_R[2]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_R[2]}
# VGA red bit 3
set_location_assignment PIN_B7 -to {VGA_R[3]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_R[3]}
# VGA red bit 4
set_location_assignment PIN_C6 -to {VGA_R[4]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_R[4]}
# VGA green bit 0
set_location_assignment PIN_B6 -to {VGA_G[0]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_G[0]}
# VGA green bit 1
set_location_assignment PIN_A7 -to {VGA_G[1]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_G[1]}
# VGA green bit 2
set_location_assignment PIN_J8 -to {VGA_G[2]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_G[2]}
# VGA green bit 3
set_location_assignment PIN_A8 -to {VGA_G[3]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_G[3]}
# VGA green bit 4
set_location_assignment PIN_K7 -to {VGA_G[4]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_G[4]}
# VGA green bit 5
set_location_assignment PIN_J7 -to {VGA_G[5]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_G[5]}
# VGA blue bit 0
set_location_assignment PIN_L7 -to {VGA_B[0]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_B[0]}
# VGA blue bit 1
set_location_assignment PIN_H8 -to {VGA_B[1]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_B[1]}
# VGA blue bit 2
set_location_assignment PIN_G8 -to {VGA_B[2]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_B[2]}
# VGA blue bit 3
set_location_assignment PIN_E9 -to {VGA_B[3]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_B[3]}
# VGA blue bit 4
set_location_assignment PIN_D9 -to {VGA_B[4]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_B[4]}
# J3_IO44 / U5 pin 44
set_location_assignment PIN_H9 -to {VGA_HSYNC_N}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_HSYNC_N}
# J3_IO43 / U5 pin 43
set_location_assignment PIN_J9 -to {VGA_VSYNC_N}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {VGA_VSYNC_N}
# RP2040 GPIO3 / J2_IO43 / U6 pin 43. The RP2040 pad pulls low at reset.
set_location_assignment PIN_R9 -to {KEY1_RP2040_N}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {KEY1_RP2040_N}
set_instance_assignment -name WEAK_PULL_UP_RESISTOR OFF -to KEY1_RP2040_N
# RP2040 GPIO4 / J2_IO42 / U6 pin 42
set_location_assignment PIN_U11 -to {spi_miso}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {spi_miso}
# RP2040 GPIO5 / J2_IO41 / U6 pin 41
set_location_assignment PIN_U12 -to {spi_cs}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {spi_cs}
# RP2040 GPIO6 / J2_IO40 / U6 pin 40
set_location_assignment PIN_V9 -to {spi_clk}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {spi_clk}
# RP2040 GPIO7 / J2_IO39 / U6 pin 39
set_location_assignment PIN_V10 -to {spi_mosi}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {spi_mosi}
# JP1 pin 3 / J2_IO60 (R63 pull-up)
set_location_assignment PIN_AB6 -to {CAS_IN}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {CAS_IN}
# JP1 pin 5 / J2_IO58
set_location_assignment PIN_AA7 -to {CAS_OUT}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {CAS_OUT}
# JP1 pin 6 / J2_IO57
set_location_assignment PIN_AB7 -to {SPK_OUT}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SPK_OUT}
# JP1 pin 7 / J2_IO56
set_location_assignment PIN_AA8 -to {AN0}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {AN0}
# JP1 pin 8 / J2_IO55
set_location_assignment PIN_AB8 -to {AN1}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {AN1}
# JP1 pin 9 / J2_IO54
set_location_assignment PIN_R6 -to {AN2}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {AN2}
# JP1 pin 10 / J2_IO53
set_location_assignment PIN_R5 -to {AN3}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {AN3}
# J3_IO26 / U5 pin 26; Ethernet PHY reset
set_location_assignment PIN_F15 -to {PHY_RESET_N}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_RESET_N}
# J9 SPI: J3 mates core U5. DAT1 and DAT2 stay unassigned.
# J3_IO10 / U5 pin 10: DAT0/MISO
set_location_assignment PIN_D19 -to {SD_CARD_DAT0}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_CARD_DAT0}
# J3_IO11 / U5 pin 11: SCLK
set_location_assignment PIN_C20 -to {SD_CARD_CLK}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_CARD_CLK}
# J3_IO12 / U5 pin 12: CMD/MOSI
set_location_assignment PIN_B20 -to {SD_CARD_CMD}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_CARD_CMD}
# J3_IO13 / U5 pin 13: DAT3/CS_N
set_location_assignment PIN_A20 -to {SD_CARD_DAT3}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {SD_CARD_DAT3}
# The SPI slave is point-to-point. CS must be high before a transaction.
# Weak pull-up is a fallback; firmware must explicitly drive idle states.
set_instance_assignment -name WEAK_PULL_UP_RESISTOR ON -to spi_cs
# Place SDRAM read capture registers at the I/O periphery.
for {set bit 0} {$bit < 32} {incr bit} {
    set_instance_assignment -name FAST_INPUT_REGISTER ON \
        -to [format {SD_data[%d]} $bit]
}
# RTL8211EG MII, and dedicated RP2040 hardware SPI1 (GPIO8..11).
set_location_assignment PIN_C18 -to {PHY_MDC}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_MDC}
set_location_assignment PIN_C19 -to {PHY_MDIO}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_MDIO}
set_location_assignment PIN_B13 -to {PHY_GTX_CLK}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_GTX_CLK}
set_location_assignment PIN_A14 -to {PHY_TXEN}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_TXEN}
set_location_assignment PIN_C16 -to {PHY_TXCLK}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_TXCLK}
set_location_assignment PIN_A18 -to {PHY_TXER}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_TXER}
set_location_assignment PIN_A9 -to {PHY_RXDV}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_RXDV}
set_location_assignment PIN_D12 -to {PHY_RXCLK}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_RXCLK}
set_location_assignment PIN_A12 -to {PHY_RXER}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_RXER}
set_location_assignment PIN_AB10 -to {eth_spi_miso}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {eth_spi_miso}
set_location_assignment PIN_AB11 -to {eth_spi_cs}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {eth_spi_cs}
set_location_assignment PIN_AB13 -to {eth_spi_clk}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {eth_spi_clk}
set_location_assignment PIN_AB12 -to {eth_spi_mosi}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {eth_spi_mosi}
set_location_assignment PIN_A15 -to {PHY_TXD[0]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_TXD[0]}
set_location_assignment PIN_E15 -to {PHY_TXD[1]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_TXD[1]}
set_location_assignment PIN_B15 -to {PHY_TXD[2]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_TXD[2]}
set_location_assignment PIN_C15 -to {PHY_TXD[3]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_TXD[3]}
set_location_assignment PIN_B16 -to {PHY_TXD[4]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_TXD[4]}
set_location_assignment PIN_B17 -to {PHY_TXD[5]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_TXD[5]}
set_location_assignment PIN_B18 -to {PHY_TXD[6]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_TXD[6]}
set_location_assignment PIN_A17 -to {PHY_TXD[7]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_TXD[7]}
set_location_assignment PIN_A10 -to {PHY_RXD[0]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_RXD[0]}
set_location_assignment PIN_G12 -to {PHY_RXD[1]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_RXD[1]}
set_location_assignment PIN_H11 -to {PHY_RXD[2]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_RXD[2]}
set_location_assignment PIN_E12 -to {PHY_RXD[3]}
set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to {PHY_RXD[3]}
set_instance_assignment -name WEAK_PULL_UP_RESISTOR ON -to eth_spi_cs

# MII source-synchronous I/O: keep capture/launch registers at the pads.
foreach port {PHY_RXDV PHY_RXER PHY_RXD[0] PHY_RXD[1] PHY_RXD[2] PHY_RXD[3]} {
    set_instance_assignment -name FAST_INPUT_REGISTER ON -to $port
}
foreach port {PHY_TXEN PHY_TXD[0] PHY_TXD[1] PHY_TXD[2] PHY_TXD[3]} {
    set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to $port
}
