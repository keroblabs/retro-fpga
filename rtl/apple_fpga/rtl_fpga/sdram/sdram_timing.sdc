# Two W9825G6KH x16 chips: 32-bit DQ, four DQM, same-phase forwarded clock.
# Source this file in the BOARD timing script, then call the procedure below
# with measured min/max trace delays and clock uncertainty (all in ns).
# At 100.7 MHz use period_ns=1000.0/100.7 and CLOCK_HZ=100_700_000 in RTL.
# No fabricated board delays or FPGA pin assignments are supplied here.
# The board script must also constrain MMU/BRIDGE I/O if they are physical
# ports, reset recovery/removal, clock-output placement, I/O standards/loads,
# and any other clocks. Do not false-path the SDRAM DQ inputs or related clocks.
# Adapt port names if the physical board wrapper uses different names.
proc constrain_sdram_block {period_ns clock_board_min clock_board_max \
    command_board_min command_board_max dq_board_min dq_board_max \
    uncertainty_ns {cas_latency 2} {speed_grade 6}} {
    if {$period_ns <= 0 || $period_ns > 1000 || $clock_board_min < 0 || $command_board_min < 0 ||
        $dq_board_min < 0 || $uncertainty_ns < 0 ||
        $clock_board_max < $clock_board_min ||
        $command_board_max < $command_board_min || $dq_board_max < $dq_board_min} {
        error "Invalid SDRAM timing inputs; use measured board delays in ns"
    }
    if {$cas_latency != 2 && $cas_latency != 3} {error "SDRAM CL must be 2 or 3"}
    if {$speed_grade != 5 && $speed_grade != 6 && $speed_grade != 75} {
        error "W9825G6KH speed grade must be 5, 6 or 75"
    }
    set min_period [expr {$cas_latency == 2 ? ($speed_grade == 75 ? 10.0 : 7.5) :
                         ($speed_grade == 5 ? 5.0 : ($speed_grade == 6 ? 6.0 : 7.5))}]
    if {$period_ns < $min_period} {error "Clock exceeds W9825G6KH speed/CAS rating"}

    create_clock -name sdram_system -period $period_ns [get_ports clk]
    create_generated_clock -name sdram_forwarded -source [get_ports clk] \
        -divide_by 1 [get_ports SD_clk]
    set_clock_uncertainty $uncertainty_ns [get_clocks {sdram_system sdram_forwarded}]

    set tac_max [expr {$cas_latency == 2 ? 6.0 :
                      ($speed_grade == 5 ? 4.5 : ($speed_grade == 6 ? 5.0 : 5.4))}]
    set toh_min 3.0
    set setup_ns 1.5
    set hold_ns [expr {$speed_grade == 6 ? 0.8 : 1.0}]
    set dq_ports [get_ports {SD_data[*]}]
    set command_ports [get_ports {SD_addr[*] SD_ba[*] SD_dqm[*] SD_cs SD_we SD_ras SD_cas SD_cke}]

    # Input delays are measured relative to the clock at the FPGA SD_clk pad.
    set_input_delay -clock sdram_forwarded -max \
        [expr {$clock_board_max + $tac_max + $dq_board_max}] $dq_ports
    set_input_delay -clock sdram_forwarded -min \
        [expr {$clock_board_min + $toh_min + $dq_board_min}] $dq_ports

    # Output max = external setup + data flight - clock flight.
    # Output min = data flight - clock flight - external hold (signed).
    set_output_delay -clock sdram_forwarded -max \
        [expr {$setup_ns + $command_board_max - $clock_board_min}] $command_ports
    set_output_delay -clock sdram_forwarded -min \
        [expr {$command_board_min - $clock_board_max - $hold_ns}] $command_ports
    set_output_delay -clock sdram_forwarded -max \
        [expr {$setup_ns + $dq_board_max - $clock_board_min}] $dq_ports
    set_output_delay -clock sdram_forwarded -min \
        [expr {$dq_board_min - $clock_board_max - $hold_ns}] $dq_ports
}
