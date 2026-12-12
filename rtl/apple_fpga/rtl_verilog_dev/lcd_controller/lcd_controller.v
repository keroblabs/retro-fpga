// Standalone LM64183P 640x480 dual-scan monochrome interface.
// Not connected to the existing VGA/SHR path; memory address translation
// is intentionally external. See README.md for the fetch contract.
module lcd_controller #(
    parameter BORDER_ON = 1'b1  // LM64183P H=black/ON; blank edges are black
) (
    input  wire        sys_clk,         // 50 MHz oscillator
    input  wire        reset_n,
    input  wire [31:0] video_data,      // valid by the requested CPU rising edge
    input  wire        wide_mode,       // 1: AUX/MAIN, 0: doubled MAIN pixels

    output wire        cpu_clk,         // 50 MHz / 48 = 1.041666... MHz
    output wire        fetch_req,       // asserted after CPU falling edge
    output wire        fetch_lower,     // 0 = upper half, 1 = lower half
    output wire [7:0]  fetch_apple_line,// 0..191
    output wire [4:0]  fetch_word,      // 0..19 (28 pixels per word)

    output wire        lcd_s,
    output wire        lcd_cp1,
    output wire        lcd_cp2,
    output wire [3:0]  lcd_du,
    output wire [3:0]  lcd_dl,
    output wire        upper_underrun,  // sticky after any missing read block
    output wire        lower_underrun
);
    wire cpu_fall_ce, cpu_rise_ce, cp2_fall_ce, cp2_rise_ce;
    wire cp2_advance_ce;
    lcd_clock_gen u_clocks (
        .clk(sys_clk), .reset_n(reset_n),
        .cpu_clk(cpu_clk), .cp2_clk(lcd_cp2),
        .cpu_fall_ce(cpu_fall_ce), .cpu_rise_ce(cpu_rise_ce),
        .cp2_fall_ce(cp2_fall_ce), .cp2_rise_ce(cp2_rise_ce),
        .cp2_advance_ce(cp2_advance_ce)
    );

    wire [7:0] scan_row, group_col;
    wire upper_active, lower_active, upper_pop, lower_pop;
    wire upper_flush, lower_flush;
    lcd_scan_timing u_scan (
        .clk(sys_clk), .reset_n(reset_n),
        .cp2_fall_ce(cp2_fall_ce), .cp2_rise_ce(cp2_rise_ce),
        .cp2_advance_ce(cp2_advance_ce),
        .s(lcd_s), .cp1(lcd_cp1),
        .scan_row(scan_row), .group_col(group_col),
        .upper_active(upper_active), .lower_active(lower_active),
        .upper_pop(upper_pop), .lower_pop(lower_pop),
        .upper_flush(upper_flush), .lower_flush(lower_flush)
    );

    wire upper_can_write, lower_can_write;
    wire wr_upper, wr_lower;
    lcd_fetch_scheduler u_fetch (
        .clk(sys_clk), .reset_n(reset_n),
        .cpu_fall_ce(cpu_fall_ce), .cpu_rise_ce(cpu_rise_ce),
        .scan_row(scan_row),
        .upper_can_write(upper_can_write),
        .lower_can_write(lower_can_write),
        .fetch_req(fetch_req), .fetch_lower(fetch_lower),
        .fetch_apple_line(fetch_apple_line), .fetch_word(fetch_word),
        .wr_upper(wr_upper), .wr_lower(wr_lower)
    );

    wire [27:0] expanded_pixels;
    lcd_pixel_unpack u_unpack (
        .word_in(video_data), .wide_mode(wide_mode),
        .pixels(expanded_pixels)
    );

    wire [3:0] upper_nibble, lower_nibble;
    lcd_pair_buffer u_upper (
        .clk(sys_clk), .reset_n(reset_n), .flush(upper_flush),
        .wr_en(wr_upper), .wr_pixels(expanded_pixels),
        .pop(upper_pop), .can_write(upper_can_write),
        .lcd_nibble(upper_nibble), .underrun(upper_underrun)
    );
    lcd_pair_buffer u_lower (
        .clk(sys_clk), .reset_n(reset_n), .flush(lower_flush),
        .wr_en(wr_lower), .wr_pixels(expanded_pixels),
        .pop(lower_pop), .can_write(lower_can_write),
        .lcd_nibble(lower_nibble), .underrun(lower_underrun)
    );

    wire visible_col = (group_col >= 8'd10) &&
                       (group_col < 8'd150);
    assign lcd_du = (upper_active && visible_col)
                    ? upper_nibble : {4{BORDER_ON}};
    assign lcd_dl = (lower_active && visible_col)
                    ? lower_nibble : {4{BORDER_ON}};
endmodule
