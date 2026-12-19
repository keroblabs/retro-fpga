# Run in the fitted apple_iie project directory with quartus_sta -t.
# Keep full path diagnostics separate from the default multicorner summary.
project_open apple_iie -revision apple_iie
create_timing_netlist -model slow
read_sdc
update_timing_netlist
set sys [get_clocks {*PLL_OUTPUT_COUNTER*divclk}]
if {[get_collection_size $sys] != 1} {
    error "Expected exactly one PLL system clock"
}
foreach {label clock} [list system $sys rx eth_rx_clk tx eth_tx_clk] {
    report_timing -setup -to_clock $clock -npaths 10 -detail full_path \
        -file eth_${label}_setup.rpt
    report_timing -hold -to_clock $clock -npaths 10 -detail full_path \
        -file eth_${label}_hold.rpt
    if {$label ne "system"} {
        report_timing -recovery -to_clock $clock -npaths 5 -detail full_path \
            -file eth_${label}_recovery.rpt
    }
}
set rx_ports [get_ports {PHY_RXD[*] PHY_RXDV PHY_RXER}]
set tx_ports [get_ports {PHY_TXD[3] PHY_TXD[2] PHY_TXD[1] PHY_TXD[0] PHY_TXEN}]
foreach check {setup hold} {
    report_timing -$check -from $rx_ports -npaths 10 -detail full_path \
        -file eth_rx_pins_${check}.rpt
    report_timing -$check -to $tx_ports -npaths 10 -detail full_path \
        -file eth_tx_pins_${check}.rpt
}
delete_timing_netlist
project_close
