# Initial fit constraints, not a physical timing sign-off.
# The input oscillator is 50 MHz; derive the actual output of the
# fractional PLL. Do not invent a second primary system clock.
create_clock -name clk_50m -period 20.000 [get_ports CLK_50M]
derive_pll_clocks

# Cyclone V fractional-N PLL derivation creates BOTH a VCO clock
# (FRACTIONAL_PLL|vcoph[0]) and the divided user clock
# (PLL_OUTPUT_COUNTER|divclk). Select the latter in the board PLL
# instance, regardless of enumeration order; never use the VCO or the
# input reference as the SDRAM master. Fail on absent/ambiguous output.
set system_count 0
set derived_names {}
foreach_in_collection candidate [get_clocks *] {
    set candidate_name [get_clock_info -name $candidate]
    if {$candidate_name ne "clk_50m"} {
        lappend derived_names $candidate_name
    }
    if {[string match {*u_pll|u_ip|*PLL_OUTPUT_COUNTER|divclk} $candidate_name]} {
        incr system_count
        set system_clk $candidate
    }
}
if {$system_count != 1} {
    error "Expected one Apple PLL divided output clock, found $system_count (derived clocks: $derived_names)"
}
set period_ns [get_clock_info -period $system_clk]
# Require an achieved clock very close to a supported profile. The same
# CLOCK_HZ parameter configures every internal timer and the PLL itself.
set slow_period [expr {1000.0 / 50.35}]
set fast_period [expr {1000.0 / 100.7}]
if {abs($period_ns-$slow_period) > 0.01 && abs($period_ns-$fast_period) > 0.01} {
    error "Unsupported achieved master period: $period_ns ns"
}
puts "INFO: Apple system PLL output [get_clock_info -name $system_clk], period $period_ns ns"

# First-fit assumptions ONLY (ns): 0..2 ns one-way PCB delay for each
# signal group and 0.5 ns additional clock uncertainty. No PCB stackup/length measurements
# have yet been supplied. Replace these bounds before physical sign-off.
# Reuse the qualified controller's delay equations, not a duplicate.
source ../../../rtl/apple_fpga/rtl_fpga/sdram/sdram_timing.sdc
constrain_sdram_block $period_ns 0.0 2.0 0.0 2.0 0.0 2.0 0.5 2 6 $system_clk
puts "WARNING: SDRAM board flight-time/uncertainty bounds are provisional (first fit only)"

# These four board inputs enter explicit two-stage synchronizers only.
# Both active-low reset inputs asynchronously assert PLL and Apple reset.
# No SPI internal clock-domain cuts, no SDRAM DQ false paths.
set_false_path -from [get_ports {spi_cs spi_clk spi_mosi CAS_IN KEY1_N KEY1_RP2040_N}]
# VGA/cassette/annunciator and MISO outputs do not have an external
# synchronous sampling clock in this build. Bound their internal output
# propagation by a master period; final SPI electrical timing is deferred.
set_max_delay -to [get_ports {VGA_R[*] VGA_G[*] VGA_B[*] VGA_HSYNC_N VGA_VSYNC_N spi_miso CAS_OUT SPK_OUT AN0 AN1 AN2 AN3}] $period_ns

# SD mode 0: SCK is a registered output, not an internal clock. DAT0 is
# sampled on the master edge that raises SCK, >=4 master periods after the
# preceding falling edge. The output allowance includes PLL clock insertion
# and FPGA pad delay. 10+8 ns leaves ~21.7 ns at 100.7 MHz for board round
# trip, card output and margin (~17.7 ns after 2 ns in each PCB direction).
# These budgets are provisional, not measured card setup/hold constraints.
set_max_delay -to [get_ports {SD_CARD_CLK SD_CARD_CMD SD_CARD_DAT3}] 10.0
set_max_delay -from [get_ports SD_CARD_DAT0] 8.0

# MII PHY clock inputs (worst case 100 Mb/s). At 10 Mb/s these are 2.5 MHz.
create_clock -name eth_rx_clk -period 40.000 [get_ports PHY_RXCLK]
create_clock -name eth_tx_clk -period 40.000 [get_ports PHY_TXCLK]
# Bundled frame data/length are protected by ownership toggles and
# dual-clock RAM; all single-bit control crossings are synchronized.
# A single named group cuts only this clock against all other clocks.
# Do not pass the PLL iterator handle (clk_2): TimeQuest interprets it
# as a literal name and leaves system/MII transfers incorrectly timed.
set_clock_groups -asynchronous -group {eth_rx_clk}
set_clock_groups -asynchronous -group {eth_tx_clk}
# RTL8211EG datasheet rev 1.6 tables 62/63, 100 Mb/s:
# RX setup/hold >=10 ns at PHY, hence transition window [10,30] ns
# after the preceding rising edge. Board data-clock skew +/-2 ns.
# TX data may change 0..25 ns after the PHY rising clock edge. Clock
# and data travel in opposite directions, so round-trip PCB max is 4 ns.
# Internal rising-edge launch -> next rising capture, max budget 21 ns.
# These PCB bounds are provisional; no relaxation of MII clock frequency.
set_input_delay -clock eth_rx_clk -max 32.0 [get_ports {PHY_RXD[*] PHY_RXDV PHY_RXER}]
set_input_delay -clock eth_rx_clk -min 8.0 [get_ports {PHY_RXD[*] PHY_RXDV PHY_RXER}]
set_output_delay -clock eth_tx_clk -max 19.0 [get_ports {PHY_TXD[3] PHY_TXD[2] PHY_TXD[1] PHY_TXD[0] PHY_TXEN}]
set_output_delay -clock eth_tx_clk -min 0.0 [get_ports {PHY_TXD[3] PHY_TXD[2] PHY_TXD[1] PHY_TXD[0] PHY_TXEN}]
set_false_path -from [get_ports {eth_spi_cs eth_spi_clk eth_spi_mosi PHY_MDIO}]
set_max_delay -to [get_ports {eth_spi_miso PHY_MDC PHY_MDIO PHY_RESET_N}] $period_ns

# Include the MII clocks in device clock uncertainty derivation.
derive_clock_uncertainty
