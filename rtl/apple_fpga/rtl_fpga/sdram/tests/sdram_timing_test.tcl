# Check the device profile and delay equations without an FPGA timing netlist.
source [file join [file dirname [info script]] .. sdram_timing.sdc]
source [file join [file dirname [info script]] timequest_constraint_mock.tcl]
proc get_ports {ports} {return $ports}
proc get_clocks {clocks} {
    set result {}
    if {[llength $::base_clocks] && "sdram_system" in $clocks} {lappend result sdram_system}
    if {[llength $::forwarded] && "sdram_forwarded" in $clocks} {lappend result sdram_forwarded}
    return $result
}
proc get_collection_size {clocks} {llength $clocks}
proc near {actual expected} {
    if {abs($actual - $expected) > 0.000001} {
        error "Expected $expected ns, got $actual ns"
    }
}
foreach {grade cas minimum tac hold} {
    5 2 7.5 6.0 1.0
    6 2 7.5 6.0 0.8
    75 2 10.0 6.0 1.0
    5 3 5.0 4.5 1.0
    6 3 6.0 5.0 0.8
    75 3 7.5 5.4 1.0
} {
    mock_reset_constraints
    constrain_sdram_block $minimum 0.2 0.4 0.8 1.6 0.3 0.6 0.1 $cas $grade
    if {$::base_clocks ne [list [list -name sdram_system -period $minimum clk]] ||
        $::forwarded ne {-name sdram_forwarded -source clk -divide_by 1 SD_clk} ||
        $::uncertainty ne {{-add -from {sdram_system sdram_forwarded} -to {sdram_system sdram_forwarded} 0.1}}} {
        error "incorrect standalone clock/uncertainty constraints"
    }
    near [dict get $::inputs [list -max {SD_data[*]}]] [expr {0.4 + $tac + 0.6}]
    near [dict get $::inputs [list -min {SD_data[*]}]] 3.5
    near [dict get $::outputs [list -max {SD_data[*]}]] 1.9
    near [dict get $::outputs [list -min {SD_data[*]}]] [expr {-0.1 - $hold}]
    if {![catch {
        constrain_sdram_block [expr {$minimum - 0.001}] 0.2 0.4 0.8 1.6 0.3 0.6 0.1 $cas $grade
    }]} {error "Overclocked grade $grade CAS $cas was accepted"}
}
mock_reset_constraints
constrain_sdram_block [expr {1000.0/100.7}] 0.2 0.4 0.8 1.6 0.3 0.6 0.1
if {![catch {
    constrain_sdram_block [expr {1000.0/100.7}] 0.2 0.4 0.8 1.6 0.3 0.6 0.1 2 75
}]} {error "Grade 75 CAS 2 incorrectly accepted at 100.7 MHz"}
if {![catch {
    constrain_sdram_block 10.0 0.2 0.4 0.8 1.6 0.3 0.6 0.1 2 7
}]} {error "Unknown speed grade accepted"}
puts "PASS W9825G6KH SDC: six speed/CAS profiles, 100.7 MHz CAS 2, delay equations and rating rejection"
