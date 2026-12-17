# Strict mock of ONLY the TimeQuest SDC command forms used by the board
# and standalone SDRAM helper. It is intentionally not a general SDC
# parser or a timing netlist. Keep argument checks aligned with Quartus
# SDC reference, and record every constraint for regression assertions.
proc mock_require {condition message} {
    if {![uplevel 1 [list expr $condition]]} {error $message}
}
proc mock_reset_constraints {} {
    set ::base_clocks {}
    set ::forwarded {}
    set ::uncertainty {}
    set ::inputs {}
    set ::outputs {}
    set ::cuts {}
    set ::max_delays {}
    set ::derive_uncertainty_count 0
}
proc create_clock {name_flag name period_flag period targets} {
    mock_require {$name_flag eq "-name" && $period_flag eq "-period" &&
        [string is double -strict $period] && $period > 0 && [llength $targets] > 0} "invalid create_clock arguments"
    lappend ::base_clocks [list $name_flag $name $period_flag $period $targets]
}
proc create_generated_clock {name_flag name source_flag source args} {
    mock_require {$name_flag eq "-name" && $source_flag eq "-source" &&
        [llength $source] == 1} "invalid create_generated_clock source"
    if {[llength $args] == 5} {
        lassign $args master_flag master divide_flag divide targets
        mock_require {$master_flag eq "-master_clock" && $master ne ""} "missing generated clock master"
    } elseif {[llength $args] == 3} {
        lassign $args divide_flag divide targets
    } else {
        error "invalid create_generated_clock argument count"
    }
    mock_require {$divide_flag eq "-divide_by" && $divide == 1 && [llength $targets] == 1} "invalid forwarded clock"
    set ::forwarded [list $name_flag $name $source_flag $source {*}$args]
}
proc set_clock_uncertainty {args} {
    if {[llength $args] != 6} {
        error "invalid set_clock_uncertainty arguments: expected -add -from clocks -to clocks uncertainty"
    }
    lassign $args add from sources to destinations value
    mock_require {$add eq "-add" && $from eq "-from" && $to eq "-to" &&
        [llength $sources] == 2 && [llength $destinations] == 2 &&
        [string is double -strict $value] && $value >= 0} "invalid set_clock_uncertainty options or value"
    lappend ::uncertainty $args
}
proc derive_clock_uncertainty {} {incr ::derive_uncertainty_count}
proc mock_delay_check {clock_flag clock bound value targets} {
    mock_require {$clock_flag eq "-clock" && $clock eq "sdram_forwarded" &&
        $bound in {-max -min} && [string is double -strict $value] &&
        [llength $targets] > 0} "invalid I/O delay arguments"
}
proc set_input_delay {clock_flag clock bound value targets} {
    mock_delay_check $clock_flag $clock $bound $value $targets
    dict set ::inputs [list $bound $targets] $value
}
proc set_output_delay {clock_flag clock bound value targets} {
    mock_delay_check $clock_flag $clock $bound $value $targets
    dict set ::outputs [list $bound $targets] $value
}
proc set_false_path {from targets} {
    mock_require {$from eq "-from" && [llength $targets] > 0} "invalid set_false_path"
    lappend ::cuts [list $from $targets]
}
proc set_max_delay {direction targets value} {
    mock_require {$direction in {-from -to} && [llength $targets] > 0 &&
        [string is double -strict $value] && $value > 0} "invalid set_max_delay"
    lappend ::max_delays [list $direction $targets $value]
}
