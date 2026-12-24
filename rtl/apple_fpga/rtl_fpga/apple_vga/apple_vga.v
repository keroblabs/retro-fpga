module apple_vga #(
    parameter integer   CLOCK_HZ  = 100_700_000,
    parameter [11:0]    BORDER_RGB = 12'h000
) (
    input wire          clk,
    input wire          reset_n,

    output wire         cpu_clk,
    output wire         cpu_rise_ce,
    output wire         cpu_fall_ce,

    output wire         fetch_req,
    output wire [7:0]   fetch_apple_line,
    output wire [4:0]   fetch_word,

    input wire [31:0]   video_data,
    input wire          video_data_valid,
    input wire          dhires_enable,
    input wire          color_enable,
    input wire [8:0]    live_controls,
    output wire [8:0]   fetch_controls,
    input wire          fetch_lores,

    output reg [3:0]    vga_r,
    output reg [3:0]    vga_g,
    output reg [3:0]    vga_b,
    output reg          vga_hsync_n,
    output reg          vga_vsync_n,
    output reg          vga_de,
    output reg          vga_pixel_ce,
    output wire         v_blanking,
    output wire         video_underrun,
    output wire         fetch_error
);
    wire                pixel_ce,
                        raw_hsync_n,
                        raw_vsync_n,
                        raw_de,
                        image_active,
                        source_start,
                        source_end,
                        frame_start;
    wire [9:0]          h_count,
                        v_count,
                        _unused_image_x;
    wire [7:0]          apple_line;
    wire                write_enable,
                        display_valid,
                        display_bank,
                        display_dhires_enable,
                        display_color_enable,
                        display_lores;
    wire [5:0]          write_address;
    wire [31:0]         write_data,
                        read_data;
    reg [31:0]          current_word,
                        next_word;
    reg [4:0]           word_index,
                        position;
    reg [1:0]           previous_hgr_bits;
    reg                 read_pending,
                        read_current_pending;
    wire                preload_current = pixel_ce && display_valid && (h_count == 10'd8);
    wire                preload_next    = pixel_ce && display_valid && (h_count == 10'd9);
    wire                prefetch_next   = pixel_ce && display_valid && image_active &&
                                          (position == 5'd27) && (word_index < 5'd18);
    wire                read_enable     = preload_current || preload_next || prefetch_next;
    wire [4:0]          read_word       = preload_current ? 5'd0 :
                                          (preload_next ? 5'd1 : word_index + 5'd2);
    wire [5:0]          read_address    = (display_bank ? 6'd20 : 6'd0) + {1'b0, read_word};
    wire                mono_bit,
                        hgr_bit,
                        hgr_prev2,
                        hgr_previous,
                        hgr_next,
                        hgr_next2,
                        hgr_colour_select;
    wire [3:0]          serial_window;
    reg [1:0]           phase_stage1;
    reg                 dhires_enable_stage1,
                        color_enable_stage1,
                        lores_stage1,
                        lores_stage2,
                        mono_stage1,
                        hgr_stage1,
                        prev2_stage1,
                        previous_stage1,
                        next_stage1,
                        next2_stage1,
                        colour_stage1,
                        odd_stage1,
                        valid_stage1,
                        valid_stage2,
                        hsync_stage1,
                        hsync_stage2,
                        vsync_stage1,
                        vsync_stage2,
                        de_stage1,
                        de_stage2;
    reg [3:0]           window_stage1,
                        index_stage2;
    reg [11:0]          background_stage1,
                        background_stage2,
                        lores_rgb_stage1,
                        lores_rgb_stage2;
    wire [3:0]          decoded_index;
    wire [11:0]         palette_rgb,
                        lores_rgb;
    // Vertical status must stay constant across horizontal porches.
    assign v_blanking = (v_count >= 10'd480);

    // Marks the RGB/sync/DE update on this edge, for post-edge observers.
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) vga_pixel_ce <= 1'b0;
        else vga_pixel_ce <= pixel_ce;
    end

    apple_vga_clock_enables #
    (
        .CLOCK_HZ       (CLOCK_HZ)
    ) u_clocks (
        .clk            (clk),
        .reset_n        (reset_n),
        .pixel_ce       (pixel_ce),
        .cpu_clk        (cpu_clk),
        .cpu_rise_ce    (cpu_rise_ce),
        .cpu_fall_ce    (cpu_fall_ce)
    );

    apple_vga_timing u_timing (
        .clk            (clk),
        .reset_n        (reset_n),
        .pixel_ce       (pixel_ce),
        .h_count        (h_count),
        .v_count        (v_count),
        .hsync_n        (raw_hsync_n),
        .vsync_n        (raw_vsync_n),
        .display_enable (raw_de),
        .image_active   (image_active),
        .image_x        (_unused_image_x),
        .apple_line     (apple_line),
        .source_start   (source_start),
        .source_end     (source_end),
        .frame_start    (frame_start)
    );

    apple_vga_fetch u_fetch (
        .clk              (clk),
        .reset_n          (reset_n),
        .frame_start      (frame_start),
        .source_start     (source_start),
        .source_end       (source_end),
        .source_line      (apple_line),
        .live_controls    (live_controls),
        .fetch_controls   (fetch_controls),
        .fetch_lores      (fetch_lores),
        .fetch_req        (fetch_req),
        .fetch_apple_line (fetch_apple_line),
        .fetch_word       (fetch_word),
        .video_data       (video_data),
        .video_data_valid (video_data_valid),
        .dhires_enable    (dhires_enable),
        .color_enable     (color_enable),
        .write_enable     (write_enable),
        .write_address    (write_address),
        .write_data       (write_data),
        .display_valid    (display_valid),
        .display_bank     (display_bank),
        .display_dhires_enable (display_dhires_enable),
        .display_color_enable  (display_color_enable),
        .display_lores    (display_lores),
        .video_underrun   (video_underrun),
        .fetch_error      (fetch_error)
    );

    apple_vga_line_buffer u_lines (
        .clk            (clk),
        .write_enable   (write_enable),
        .write_address  (write_address),
        .write_data     (write_data),
        .read_enable    (read_enable),
        .read_address   (read_address),
        .read_data      (read_data)
    );

    apple_vga_unpack u_unpack (
        .word_in            (current_word),
        .next_wide_bits      (next_word[2:0]),
        .next_hgr_bits       (next_word[9:8]),
        .previous_hgr_bits   (previous_hgr_bits),
        .first_word          (word_index == 5'd0),
        .last_word           (word_index == 5'd19),
        .wide_mode           (display_dhires_enable),
        .position            (position),
        .mono_bit            (mono_bit),
        .hgr_bit             (hgr_bit),
        .hgr_prev2           (hgr_prev2),
        .hgr_previous        (hgr_previous),
        .hgr_next            (hgr_next),
        .hgr_next2           (hgr_next2),
        .hgr_colour_select   (hgr_colour_select),
        .serial_window       (serial_window)
    );

    apple_vga_lores u_lores (
        .word_in        (current_word),
        .wide_mode      (display_dhires_enable),
        .position       (position),
        .lower_half     (apple_line[2]),
        .rgb            (lores_rgb)
    );

    apple_vga_artifact u_artifact (
        .dhires_enable       (dhires_enable_stage1),
        .color_enable        (color_enable_stage1),
        .mono_bit            (mono_stage1),
        .hgr_bit             (hgr_stage1),
        .hgr_prev2           (prev2_stage1),
        .hgr_previous        (previous_stage1),
        .hgr_next            (next_stage1),
        .hgr_next2           (next2_stage1),
        .hgr_colour_select   (colour_stage1),
        .native_odd          (odd_stage1),
        .serial_window       (window_stage1),
        .serial_phase        (phase_stage1),
        .palette_index       (decoded_index)
    );

    apple_vga_palette u_palette (
        .palette_index  (index_stage2),
        .rgb            (palette_rgb)
    );

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            current_word        <= 32'd0;
            next_word           <= 32'd0;
            previous_hgr_bits   <= 2'b00;
            read_pending        <= 1'b0;
            read_current_pending <= 1'b0;
            word_index          <= 5'd0;
            position            <= 5'd0;
        end else begin
            read_pending         <= read_enable;
            read_current_pending <= preload_current;
            if (read_pending) begin
                if (read_current_pending) current_word <= read_data;
                else next_word <= read_data;
            end
            if (preload_current) previous_hgr_bits <= 2'b00;
            if (pixel_ce) begin
                if (!image_active) begin
                    word_index <= 5'd0;
                    position   <= 5'd0;
                end else if (position == 5'd27) begin
                    position   <= 5'd0;
                    word_index <= (word_index == 5'd19) ? 5'd0 : word_index + 5'd1;
                    if (display_valid) begin
                        current_word      <= next_word;
                        previous_hgr_bits <= current_word[30:29];
                    end
                end else begin
                    position <= position + 5'd1;
                end
            end
        end
    end

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            dhires_enable_stage1 <= 1'b0;
            color_enable_stage1  <= 1'b0;
            phase_stage1      <= 2'd0;
            lores_stage1      <= 1'b0;
            lores_stage2      <= 1'b0;
            mono_stage1       <= 1'b0;
            hgr_stage1        <= 1'b0;
            prev2_stage1      <= 1'b0;
            previous_stage1   <= 1'b0;
            next_stage1       <= 1'b0;
            next2_stage1      <= 1'b0;
            colour_stage1     <= 1'b0;
            odd_stage1        <= 1'b0;
            valid_stage1      <= 1'b0;
            valid_stage2      <= 1'b0;
            hsync_stage1      <= 1'b1;
            hsync_stage2      <= 1'b1;
            vsync_stage1      <= 1'b1;
            vsync_stage2      <= 1'b1;
            de_stage1         <= 1'b0;
            de_stage2         <= 1'b0;
            window_stage1     <= 4'd0;
            index_stage2      <= 4'd0;
            background_stage1 <= 12'd0;
            background_stage2 <= 12'd0;
            lores_rgb_stage1  <= 12'd0;
            lores_rgb_stage2  <= 12'd0;
            vga_r             <= 4'd0;
            vga_g             <= 4'd0;
            vga_b             <= 4'd0;
            vga_hsync_n       <= 1'b1;
            vga_vsync_n       <= 1'b1;
            vga_de            <= 1'b0;
        end else if (pixel_ce) begin
            dhires_enable_stage1 <= display_dhires_enable;
            color_enable_stage1  <= display_color_enable;
            phase_stage1      <= position[1:0];
            lores_stage1      <= display_lores;
            lores_rgb_stage1  <= lores_rgb;
            mono_stage1       <= mono_bit;
            hgr_stage1        <= hgr_bit;
            prev2_stage1      <= hgr_prev2;
            previous_stage1   <= hgr_previous;
            next_stage1       <= hgr_next;
            next2_stage1      <= hgr_next2;
            colour_stage1     <= hgr_colour_select;
            odd_stage1        <= position[1];
            window_stage1     <= serial_window;
            valid_stage1      <= image_active && display_valid;
            hsync_stage1      <= raw_hsync_n;
            vsync_stage1      <= raw_vsync_n;
            de_stage1         <= raw_de;
            background_stage1 <= (raw_de && !image_active) ? BORDER_RGB : 12'd0;
            index_stage2      <= decoded_index;
            lores_stage2      <= lores_stage1;
            lores_rgb_stage2  <= lores_rgb_stage1;
            valid_stage2      <= valid_stage1;
            hsync_stage2      <= hsync_stage1;
            vsync_stage2      <= vsync_stage1;
            de_stage2         <= de_stage1;
            background_stage2 <= background_stage1;
            {vga_r, vga_g, vga_b} <= valid_stage2 ?
                                    (lores_stage2 ? lores_rgb_stage2 : palette_rgb) :
                                    background_stage2;
            vga_hsync_n       <= hsync_stage2;
            vga_vsync_n       <= vsync_stage2;
            vga_de            <= de_stage2;
        end
    end
endmodule
