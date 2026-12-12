// LM64183P: 160 four-pixel transfers in each of 240 dual-panel rows.
// Physical DU row = scan_row, DL row = scan_row + 240.
// CP2 and CP1 latch on falling edges. Pixel data changes 80 ns
// AFTER CP2 falls so the panel's 40 ns data-hold requirement is met.
// CP1 is asserted immediately after the final CP2 fall of a row and
// deasserted at the next CP2 rise (160 ns high at 50 MHz).
// S brackets the CP1 falling edge at the 239 -> 0 frame boundary.
module lcd_scan_timing (
    input  wire       clk,
    input  wire       reset_n,
    input  wire       cp2_fall_ce,
    input  wire       cp2_rise_ce,
    input  wire       cp2_advance_ce,
    output reg        s,
    output reg        cp1,
    output reg [7:0]  scan_row,
    output reg [7:0]  group_col,
    output wire       upper_active,
    output wire       lower_active,
    output wire       upper_pop,
    output wire       lower_pop,
    output wire       upper_flush,
    output wire       lower_flush
);
    wire in_window = (group_col >= 8'd10) && (group_col < 8'd150);

    assign upper_active = (scan_row >= 8'd48);
    assign lower_active = (scan_row <= 8'd191);
    assign upper_pop = cp2_advance_ce && in_window && upper_active;
    assign lower_pop = cp2_advance_ce && in_window && lower_active;

    // Once a half is no longer visible, discard any cold-start residue.
    // No active data is queued during its inactive portion of the frame.
    wire end_row = cp2_advance_ce && (group_col == 8'd159);
    assign upper_flush = end_row && (scan_row == 8'd239);
    assign lower_flush = end_row && (scan_row == 8'd191);

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            s         <= 1'b0;
            cp1       <= 1'b0;
            scan_row  <= 8'd0;
            group_col <= 8'd0;
        end else begin
            if (cp2_rise_ce)
                cp1 <= 1'b0;

            // Clock the column data and frame marker into the panel.
            // These are asserted at the actual last CP2 falling edge.
            if (cp2_fall_ce && (group_col == 8'd159)) begin
                cp1 <= 1'b1;
                s <= (scan_row == 8'd239);
            end

            // Delay internal address advancement and pixel-buffer popping.
            // The panel has already sampled the preceding nibble.
            if (cp2_advance_ce) begin
                if (group_col == 8'd159) begin
                    group_col <= 8'd0;
                    scan_row <= (scan_row == 8'd239)
                              ? 8'd0 : scan_row + 8'd1;
                end else begin
                    group_col <= group_col + 8'd1;
                    if (group_col == 8'd0)
                        s <= 1'b0;
                end
            end
        end
    end
endmodule
