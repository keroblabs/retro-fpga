# Check the device profile and delay equations without an FPGA timing netlist.
source [file join [file dirname [info script]] .. sdram_timing.sdc]
proc get_ports {ports} {return $ports}
proc get_clocks {clocks} {return $clocks}
proc create_clock {args} {}
proc create_generated_clock {args} {}
proc set_clock_uncertainty {args} {}
proc set_input_delay {args} {
    global input_delays
    dict set input_delays [lindex $args 2] [lindex $args 3]
}
proc set_output_delay {args} {
    global output_delays
    dict set output_delays [list [lindex $args 2] [lindex $args 4]] [lindex $args 3]
}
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
    constrain_sdram_block $minimum 0.2 0.4 0.8 1.6 0.3 0.6 0.1 $cas $grade
    near [dict get $input_delays -max] [expr {0.4 + $tac + 0.6}]
    near [dict get $input_delays -min] 3.5
    near [dict get $output_delays [list -max {SD_data[*]}]] 1.9
    near [dict get $output_delays [list -min {SD_data[*]}]] [expr {-0.1 - $hold}]
    if {![catch {
        constrain_sdram_block [expr {$minimum - 0.001}] 0.2 0.4 0.8 1.6 0.3 0.6 0.1 $cas $grade
    }]} {error "Overclocked grade $grade CAS $cas was accepted"}
}
constrain_sdram_block [expr {1000.0/100.7}] 0.2 0.4 0.8 1.6 0.3 0.6 0.1
if {![catch {
    constrain_sdram_block [expr {1000.0/100.7}] 0.2 0.4 0.8 1.6 0.3 0.6 0.1 2 75
}]} {error "Grade 75 CAS 2 incorrectly accepted at 100.7 MHz"}
if {![catch {
    constrain_sdram_block 10.0 0.2 0.4 0.8 1.6 0.3 0.6 0.1 2 7
}]} {error "Unknown speed grade accepted"}
puts "PASS W9825G6KH SDC: six speed/CAS profiles, 100.7 MHz CAS 2, delay equations and rating rejection"
