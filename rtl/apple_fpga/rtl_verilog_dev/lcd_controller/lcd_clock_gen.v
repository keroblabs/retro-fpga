// 50 MHz reference clock: CPU phase = /48, LCD CP2 = /16.
// Clock enables, rather than internally generated clocks, drive the RTL.
module lcd_clock_gen (
    input  wire clk,
    input  wire reset_n,
    output wire cpu_clk,
    output wire cp2_clk,
    output wire cpu_fall_ce,
    output wire cpu_rise_ce,
    output wire cp2_fall_ce,
    output wire cp2_rise_ce,
    output wire cp2_advance_ce
);
    reg [5:0] phase;

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n)
            phase <= 6'd0;
        else if (phase == 6'd47)
            phase <= 6'd0;
        else
            phase <= phase + 6'd1;
    end

    // Outputs originate from the registered modulo-48 counter.
    assign cpu_clk     = (phase < 6'd24);
    assign cp2_clk     = (phase[3:0] < 4'd8);

    // These qualify the 50 MHz edge that changes the corresponding output.
    assign cpu_fall_ce = (phase == 6'd23);
    assign cpu_rise_ce = (phase == 6'd47);
    assign cp2_fall_ce = (phase[3:0] == 4'd7);
    assign cp2_rise_ce = (phase[3:0] == 4'd15);
    // Advance DU/DL 80 ns after CP2 falls; Sharp requires >=40 ns hold.
    assign cp2_advance_ce = (phase[3:0] == 4'd11);
endmodule
