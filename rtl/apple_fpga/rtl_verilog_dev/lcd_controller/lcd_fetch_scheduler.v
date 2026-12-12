// Requests one 28-pixel word on a CPU falling edge; captures it on
// the next CPU rising edge (24 x 50 MHz clocks later). No memory wait
// state is supported by this initial interface.
//
// Separate upper/lower next-row and word counters. Read requests may
// be for the currently scanned row or the immediately following row.
// The buffer's can_write signal prevents overwriting an unread bank.
//
// Fetches are demand-driven. The six-fetch / one-idle relationship is
// the AVERAGE bandwidth needed with both halves active, not a fixed
// pattern: forcing an idle at an unlucky bank-refill deadline can cause
// underflow. The scheduler naturally idles whenever neither bank can
// accept another word (or neither half needs video).
module lcd_fetch_scheduler (
    input  wire       clk,
    input  wire       reset_n,
    input  wire       cpu_fall_ce,
    input  wire       cpu_rise_ce,
    input  wire [7:0] scan_row,
    input  wire       upper_can_write,
    input  wire       lower_can_write,
    output reg        fetch_req,
    output reg        fetch_lower,
    output wire [7:0] fetch_apple_line,
    output reg  [4:0] fetch_word,
    output wire       wr_upper,
    output wire       wr_lower
);
    reg [7:0] next_row_upper, next_row_lower;
    reg [4:0] next_word_upper, next_word_lower;
    reg       prefer_lower;
    reg [8:0] apple_line_int;

    wire [7:0] scan_next = (scan_row == 8'd239)
                           ? 8'd0 : scan_row + 8'd1;

    wire upper_visible = (next_row_upper >= 8'd48);
    wire lower_visible = (next_row_lower <= 8'd191);
    wire upper_near = (next_row_upper == scan_row) ||
                      (next_row_upper == scan_next);
    wire lower_near = (next_row_lower == scan_row) ||
                      (next_row_lower == scan_next);

    wire want_upper = upper_visible && upper_near && upper_can_write;
    wire want_lower = lower_visible && lower_near && lower_can_write;
    wire unused_applel_line = apple_line_int[0];

    assign wr_upper = cpu_rise_ce && fetch_req && !fetch_lower;
    assign wr_lower = cpu_rise_ce && fetch_req &&  fetch_lower;

    // Apple line = (scan_row + 240 - 48) / 2.    
    assign fetch_apple_line = apple_line_int[8:1];

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            next_row_upper  <= 8'd0;
            next_row_lower  <= 8'd0;
            next_word_upper <= 5'd0;
            next_word_lower <= 5'd0;
            prefer_lower    <= 1'b0;
            fetch_req       <= 1'b0;
            fetch_lower     <= 1'b0;
            apple_line_int  <= 9'd0;
            fetch_word      <= 5'd0;
        end else begin
            // Advance through blank lines only when the physical scanner
            // has reached them. This permits a one-scan-line prefetch.
            if (next_row_upper == scan_row && !upper_visible)
                next_row_upper <= scan_next;
            if (next_row_lower == scan_row && !lower_visible)
                next_row_lower <= scan_next;

            if (cpu_rise_ce) begin
                fetch_req <= 1'b0;
                if (fetch_req) begin
                    if (fetch_lower) begin
                        if (next_word_lower == 5'd19) begin
                            next_word_lower <= 5'd0;
                            next_row_lower <= (next_row_lower == 8'd239)
                                              ? 8'd0 : next_row_lower + 8'd1;
                        end else
                            next_word_lower <= next_word_lower + 5'd1;
                    end else begin
                        if (next_word_upper == 5'd19) begin
                            next_word_upper <= 5'd0;
                            next_row_upper <= (next_row_upper == 8'd239)
                                              ? 8'd0 : next_row_upper + 8'd1;
                        end else
                            next_word_upper <= next_word_upper + 5'd1;
                    end
                end
            end

            if (cpu_fall_ce) begin
                fetch_req <= 1'b0;
                if (want_upper && (!want_lower || !prefer_lower)) begin
                        fetch_req        <= 1'b1;
                        fetch_lower      <= 1'b0;
                        apple_line_int <= (next_row_upper - 8'd48);
                        fetch_word       <= next_word_upper;
                        prefer_lower     <= 1'b1;
                end else if (want_lower) begin
                        fetch_req        <= 1'b1;
                        fetch_lower      <= 1'b1;
                        // Physical lower row is scan_row + 240;
                        // Apple line = (scan_row + 240 - 48) / 2.
                        apple_line_int   <= (next_row_lower + 9'd192);
                        fetch_word       <= next_word_lower;
                        prefer_lower     <= 1'b0;
                end
            end
        end
    end
endmodule
