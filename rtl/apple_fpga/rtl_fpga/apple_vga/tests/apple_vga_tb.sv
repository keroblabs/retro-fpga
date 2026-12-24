`timescale 1ns/1ps
module apple_vga_tb #(
    parameter integer   CLOCK_HZ = 100_700_000
);
    localparam integer  PIXEL_DIV = (CLOCK_HZ == 100_700_000) ? 4 : 2;
    localparam integer  CPU_DIV   = 24 * PIXEL_DIV;
    localparam real     HALF_NS   = 500_000_000.0 / CLOCK_HZ;
    localparam [11:0]   LORES_PALETTE [0:15] = '{
        12'h000, 12'h805, 12'h30d, 12'hc1f,
        12'h061, 12'h777, 12'h18f, 12'ha9f,
        12'h440, 12'he50, 12'hbbb, 12'hf7d,
        12'h1c0, 12'hcc1, 12'h4f8, 12'hfff
    };
    localparam [11:0]   LEGACY_PALETTE [0:15] = '{
        12'h000, 12'h906, 12'h22e, 12'hc3f,
        12'h080, 12'h888, 12'h09f, 12'haaf,
        12'h640, 12'hf50, 12'h888, 12'hf8e,
        12'h1d0, 12'hdd0, 12'h7fd, 12'hfff
    };
    reg                 clk = 1'b0,
                        reset_n = 1'b0,
                        provider_enable = 1'b1,
                        sw_text = 1'b1,
                        sw_hires = 1'b1,
                        sw_mixed = 1'b0;
    wire                cpu_clk,
                        cpu_rise_ce,
                        cpu_fall_ce,
                        fetch_req,
                        hsync_n,
                        vsync_n,
                        display_enable,
                        vga_pixel_ce,
                        underrun,
                        fetch_error;
    wire [7:0]          fetch_line;
    wire [4:0]          fetch_word;
    reg [31:0]          video_data = 32'd0,
                        random_state = 32'h17839abc;
    reg                 dhires_enable = 1'b0,
                        color_enable = 1'b0;
    reg                 video_valid = 1'b0,
                        provider_pending = 1'b0;
    reg [31:0]          pending_data;
    reg                 pending_dhires_enable,
                        pending_color_enable;
    integer             response_delay = 0;
    wire [3:0]          red,
                        green,
                        blue;
    integer             master_ticks = 0,
                        pixel_count = 0,
                        cpu_periods = 0,
                        frames_checked = 0,
                        request_count = 0,
                        response_count = 0,
                        writes_checked = 0,
                        mixed_pixel_checks = 0;
    integer             requested_words [0:191];
    integer             row_replays [0:191];
    integer             switch_pixel_checks [0:3];
    reg [15:0]          lores_colours_seen [0:3];
    reg [11:0]          expected_rgb_pipe [0:1];
    reg                 strict_frame = 1'b1,
                        request_active = 1'b0;
    reg [12:0]          held_request;
    reg [14:0]          previous_outputs = 15'd6;
    reg [1:0]           expected_hsync = 2'b11,
                        expected_vsync = 2'b11,
                        expected_de = 2'b00;
    reg [31:0]          unpack_word = 32'd0;
    reg [4:0]           unpack_position = 5'd0;
    reg                 unpack_wide = 1'b0,
                        lores_lower_half = 1'b0;
    wire [11:0]         lores_probe_rgb;
    wire                unpack_mono,
                        unused_hgr,
                        unused_prev2,
                        unused_previous,
                        unused_next,
                        unused_next2,
                        unused_colour;
    wire [3:0]          unused_window;
    reg                 fault_reset_n = 1'b0,
                        fault_frame = 1'b0,
                        fault_start = 1'b0,
                        fault_end = 1'b0,
                        fault_valid = 1'b0;
    reg [7:0]           fault_line = 8'd0;
    reg                 fault_dhires_enable = 1'b0,
                        fault_color_enable = 1'b0;
    wire                fault_req,
                        fault_write,
                        fault_display,
                        fault_bank,
                        fault_underrun,
                        fault_error;
    wire [7:0]          fault_fetch_line;
    wire [4:0]          fault_word;
    wire [5:0]          fault_address;
    wire [31:0]         fault_data;
    wire                fault_display_dhires_enable,
                        fault_display_color_enable;

    always #(HALF_NS) clk = !clk;

    apple_vga #
    (
        .CLOCK_HZ       (CLOCK_HZ)
    ) dut (
        .clk              (clk),
        .reset_n          (reset_n),
        .cpu_clk          (cpu_clk),
        .cpu_rise_ce      (cpu_rise_ce),
        .cpu_fall_ce      (cpu_fall_ce),
        .fetch_req        (fetch_req),
        .fetch_apple_line (fetch_line),
        .fetch_word       (fetch_word),
        .video_data       (video_data),
        .video_data_valid (video_valid),
        .dhires_enable    (dhires_enable),
        .color_enable     (color_enable),
        .SW_TEXT          (sw_text),
        .SW_HIRES         (sw_hires),
        .SW_MIXED         (sw_mixed),
        .vga_r            (red),
        .vga_g            (green),
        .vga_b            (blue),
        .vga_hsync_n      (hsync_n),
        .vga_vsync_n      (vsync_n),
        .vga_de           (display_enable),
        .v_blanking      (),
        .vga_pixel_ce     (vga_pixel_ce),
        .video_underrun   (underrun),
        .fetch_error      (fetch_error)
    );

    apple_vga_unpack unpack_probe (
        .word_in            (unpack_word),
        .next_wide_bits      (3'd0),
        .next_hgr_bits       (2'b00),
        .previous_hgr_bits   (2'b00),
        .first_word          (1'b1),
        .last_word           (1'b1),
        .wide_mode           (unpack_wide),
        .position            (unpack_position),
        .mono_bit            (unpack_mono),
        .hgr_bit             (unused_hgr),
        .hgr_prev2           (unused_prev2),
        .hgr_previous        (unused_previous),
        .hgr_next            (unused_next),
        .hgr_next2           (unused_next2),
        .hgr_colour_select   (unused_colour),
        .serial_window       (unused_window)
    );

    apple_vga_lores lores_probe (
        .word_in        (unpack_word),
        .wide_mode      (unpack_wide),
        .position       (unpack_position),
        .lower_half     (lores_lower_half),
        .rgb            (lores_probe_rgb)
    );

    apple_vga_fetch fault_probe (
        .clk              (clk),
        .reset_n          (fault_reset_n),
        .frame_start      (fault_frame),
        .source_start     (fault_start),
        .source_end       (fault_end),
        .source_line      (fault_line),
        .fetch_req        (fault_req),
        .fetch_apple_line (fault_fetch_line),
        .fetch_word       (fault_word),
        .video_data       (32'h12345678),
        .video_data_valid (fault_valid),
        .dhires_enable    (fault_dhires_enable),
        .color_enable     (fault_color_enable),
        .write_enable     (fault_write),
        .write_address    (fault_address),
        .write_data       (fault_data),
        .display_valid    (fault_display),
        .display_bank     (fault_bank),
        .display_dhires_enable (fault_display_dhires_enable),
        .display_color_enable  (fault_display_color_enable),
        .video_underrun   (fault_underrun),
        .fetch_error      (fault_error)
    );

    function automatic [31:0] payload(input integer line_number, input integer word_number);
        return 32'hc30951a7 ^ (32'(line_number) * 32'h01020408) ^
               (32'(word_number) * 32'h10204081);
    endfunction

    function automatic bit reference_bit(input int line_number, input int column_number,
                                         input bit wide_mode);
        bit [31:0] packed_word;
        int byte_number;
        if (column_number < 0 || column_number >= (wide_mode ? 560 : 280)) return 0;
        packed_word = payload(line_number, column_number / (wide_mode ? 28 : 14));
        byte_number = wide_mode ? (column_number % 28) / 7 : 1 + 2 * ((column_number % 14) / 7);
        return packed_word[byte_number * 8 + column_number % 7];
    endfunction

    function automatic [11:0] reference_rgb(input int horizontal, input int vertical,
                                             input bit line_valid);
        bit [31:0] packed_word;
        bit [7:0] colour_byte;
        bit [3:0] colour_index, pattern;
        bit wide_mode;
        int line_number, image_x, byte_number, native_x, phase;
        if (!line_valid || horizontal < 40 || horizontal >= 600 || vertical < 48 || vertical >= 432)
            return 12'h000;
        line_number = (vertical - 48) / 2;
        image_x = horizontal - 40;
        wide_mode = line_number % 2 != 0;
        packed_word = payload(line_number, image_x / 28);
        if (!sw_text && !sw_hires && !(sw_mixed && vertical >= 368)) begin
            byte_number = wide_mode ? (image_x % 28) / 7 : 1 + 2 * ((image_x % 28) / 14);
            colour_byte = packed_word[byte_number * 8 +: 8];
            colour_index = 4'(int'(colour_byte) >> (4 * ((vertical - 48) / 8 % 2)));
            return LORES_PALETTE[colour_index];
        end
        if (line_number / 2 % 2 == 0 || (sw_mixed && vertical >= 368))
            return reference_bit(line_number, image_x / (wide_mode ? 1 : 2), wide_mode) ?
                   12'hfff : 12'h000;
        if (!wide_mode) begin
            native_x = image_x / 2;
            byte_number = 1 + 2 * ((image_x % 28) / 14);
            if (reference_bit(line_number, native_x, 0)) begin
                if (reference_bit(line_number, native_x - 1, 0) ||
                    reference_bit(line_number, native_x + 1, 0)) return 12'hfff;
                if (packed_word[byte_number * 8 + 7])
                    colour_index = (native_x % 2 != 0) ? 4'h9 : 4'h6;
                else
                    colour_index = (native_x % 2 != 0) ? 4'hc : 4'h3;
            end else if (reference_bit(line_number, native_x - 1, 0) &&
                         reference_bit(line_number, native_x + 1, 0) &&
                         !(reference_bit(line_number, native_x - 2, 0) &&
                           reference_bit(line_number, native_x + 2, 0))) begin
                if (packed_word[byte_number * 8 + 7])
                    colour_index = (native_x % 2 != 0) ? 4'h6 : 4'h9;
                else
                    colour_index = (native_x % 2 != 0) ? 4'h3 : 4'hc;
            end else begin
                return 12'h000;
            end
        end else begin
            for (int offset = 0; offset < 4; offset++)
                pattern[3 - offset] = reference_bit(line_number, image_x + offset, 1);
            phase = image_x % 4;
            pattern = 4'((int'(pattern) >> phase) | (int'(pattern) << (4 - phase)));
            colour_index = {pattern[1], pattern[2], pattern[3], pattern[0]};
        end
        return LEGACY_PALETTE[colour_index];
    endfunction

    always @(negedge clk) begin
        sw_text = dut.h_count[6];
        sw_hires = dut.h_count[7];
    end

    always @(posedge clk) begin
        if (!reset_n) begin
            video_valid      <= 1'b0;
            provider_pending <= 1'b0;
            random_state     <= 32'h17839abc;
            response_delay   <= 0;
        end else begin
            random_state <= {random_state[30:0], random_state[31] ^ random_state[21] ^
                             random_state[1] ^ random_state[0]};
            video_valid <= 1'b0;
            if (fetch_req && provider_enable && !provider_pending && !video_valid &&
                (random_state[3:0] != 4'd0)) begin
                provider_pending <= 1'b1;
                pending_data     <= payload(int'(fetch_line), int'(fetch_word));
                pending_dhires_enable <= fetch_line[0];
                pending_color_enable  <= fetch_line[1];
                response_delay   <= 1 + int'(random_state[6:0]) % (CPU_DIV - 8);
            end else if (provider_pending) begin
                if (response_delay == 0) begin
                    video_data       <= pending_data;
                    dhires_enable    <= pending_dhires_enable;
                    color_enable     <= pending_color_enable;
                    video_valid      <= 1'b1;
                    provider_pending <= 1'b0;
                end else begin
                    response_delay <= response_delay - 1;
                end
            end
        end
    end

    always @(posedge clk) begin : phase_one_monitor
        bit sampled_pixel;
        bit expected_hs, expected_vs, expected_active;
        bit [11:0] source_rgb, expected_rgb;
        int horizontal, vertical;
        if (!reset_n) begin
            master_ticks = 0;
            pixel_count = 0;
            cpu_periods = 0;
            frames_checked = 0;
            request_count = 0;
            response_count = 0;
            writes_checked = 0;
            mixed_pixel_checks = 0;
            expected_hsync = 2'b11;
            expected_vsync = 2'b11;
            expected_de = 2'b00;
            expected_rgb_pipe[0] = 12'd0;
            expected_rgb_pipe[1] = 12'd0;
            previous_outputs = 15'd6;
            request_active = 0;
            for (int combination = 0; combination < 4; combination++) begin
                switch_pixel_checks[combination] = 0;
                lores_colours_seen[combination] = 16'd0;
            end
            for (int line_number = 0; line_number < 192; line_number++) begin
                requested_words[line_number] = 0;
                row_replays[line_number] = 0;
            end
        end else begin
            master_ticks++;
            sampled_pixel = dut.pixel_ce;
            if (sampled_pixel != (master_ticks % PIXEL_DIV == 0) ||
                cpu_rise_ce != (master_ticks % CPU_DIV == 0) ||
                cpu_fall_ce != (master_ticks % CPU_DIV == CPU_DIV / 2))
                $fatal(1, "divider/enable cadence mismatch");
            if (cpu_rise_ce) cpu_periods++;
            if (request_active && (!fetch_req || {fetch_line, fetch_word} != held_request))
                $fatal(1, "request changed before its response");
            if (fetch_req && !request_active) begin
                if (fetch_line > 191 || fetch_word > 19) $fatal(1, "fetch coordinate out of range");
                if (strict_frame && int'(fetch_word) != requested_words[fetch_line])
                    $fatal(1, "fetch sequence repeated or skipped a word");
                requested_words[fetch_line]++;
                request_count++;
            end
            request_active = fetch_req && !video_valid;
            held_request = {fetch_line, fetch_word};
            if (video_valid) begin
                if (!fetch_req) $fatal(1, "response without a held request");
                response_count++;
            end
            if (dut.write_enable) begin
                if (dut.write_address >= 40 || dut.write_data != payload(int'(fetch_line), int'(fetch_word)))
                    $fatal(1, "wrong packed word stored");
                if (dut.display_valid && (dut.write_address >= 20) == dut.display_bank)
                    $fatal(1, "write into displayed bank");
                writes_checked++;
            end
            if (sampled_pixel) begin
                horizontal = pixel_count % 800;
                vertical = pixel_count / 800;
                if (int'(dut.h_count) != horizontal || int'(dut.v_count) != vertical)
                    $fatal(1, "raster counter mismatch");
                if (vertical >= 48 && vertical < 432 &&
                    int'(dut.apple_line) != (vertical - 48) / 2)
                    $fatal(1, "Apple source line does not match scaled/repositioned raster");
                expected_hs = expected_hsync[1];
                expected_vs = expected_vsync[1];
                expected_active = expected_de[1];
                expected_hsync = {expected_hsync[0], !(horizontal >= 656 && horizontal < 752)};
                expected_vsync = {expected_vsync[0], !(vertical >= 490 && vertical < 492)};
                expected_de = {expected_de[0], horizontal < 640 && vertical < 480};
                source_rgb = reference_rgb(horizontal, vertical, dut.display_valid);
                expected_rgb = expected_rgb_pipe[1];
                expected_rgb_pipe[1] = expected_rgb_pipe[0];
                expected_rgb_pipe[0] = source_rgb;
                if (dut.image_active && dut.display_valid) begin
                    if (sw_mixed && vertical >= 368) mixed_pixel_checks++;
                    switch_pixel_checks[{sw_text, sw_hires}]++;
                    if (!sw_text && !sw_hires && !(sw_mixed && vertical >= 368)) begin
                        for (int colour = 0; colour < 16; colour++) begin
                            if (source_rgb == LORES_PALETTE[colour])
                                lores_colours_seen[((vertical - 48) / 2 % 2) * 2 +
                                                  (vertical - 48) / 8 % 2][colour] = 1'b1;
                        end
                    end
                end
                if (horizontal == 0 && vertical >= 48 && vertical < 432)
                    row_replays[(vertical - 48) / 2]++;
                if (strict_frame && dut.image_active && dut.display_valid &&
                    dut.current_word != payload(int'(dut.apple_line), int'(dut.word_index)))
                    $fatal(1, "synchronous line replay lost a packed word");
                if (pixel_count == 419999) begin
                    if (cpu_periods != 17500 || master_ticks != 420000 * PIXEL_DIV)
                        $fatal(1, "frame/CPU period count mismatch");
                    if (strict_frame) begin
                        if (request_count != 3840 || response_count != 3840 || writes_checked != 3840)
                            $fatal(1, "frame did not fetch each source word once");
                        if (mixed_pixel_checks != (sw_mixed ? 560 * 64 : 0))
                            $fatal(1, "mixed text band did not cover exactly VGA rows 368..431");
                        for (int line_number = 0; line_number < 192; line_number++) begin
                            if (requested_words[line_number] != 20 || row_replays[line_number] != 2)
                                $fatal(1, "source line not fetched once/replayed twice");
                        end
                        for (int combination = 0; combination < 4; combination++) begin
                            if (switch_pixel_checks[combination] == 0 ||
                                lores_colours_seen[combination] != 16'hffff)
                                $fatal(1, "incomplete LORES width/nibble/palette or switch coverage");
                        end
                    end
                    frames_checked++;
                    pixel_count = 0;
                    master_ticks = 0;
                    cpu_periods = 0;
                    request_count = 0;
                    response_count = 0;
                    writes_checked = 0;
                    mixed_pixel_checks = 0;
                    for (int line_number = 0; line_number < 192; line_number++) begin
                        requested_words[line_number] = 0;
                        row_replays[line_number] = 0;
                    end
                    for (int combination = 0; combination < 4; combination++) begin
                        switch_pixel_checks[combination] = 0;
                        lores_colours_seen[combination] = 16'd0;
                    end
                end else begin
                    pixel_count++;
                end
            end
            #0.002;
            if (vga_pixel_ce != sampled_pixel)
                $fatal(1, "public pixel enable did not mark the settled output update");
            if (sampled_pixel) begin
                if ({hsync_n, vsync_n, display_enable} != {expected_hs, expected_vs, expected_active})
                    $fatal(1, "registered sync/DE timing mismatch");
                if (strict_frame && {red, green, blue} != expected_rgb)
                    $fatal(1, "RGB pipeline mismatch at raster %0d,%0d: got %03h expected %03h",
                        horizontal, vertical, {red, green, blue}, expected_rgb);
            end else if ({red, green, blue, hsync_n, vsync_n, display_enable} != previous_outputs) begin
                $fatal(1, "RGB or sync changed outside pixel enable");
            end
            if (strict_frame && (underrun || fetch_error)) $fatal(1, "unexpected healthy-stream diagnostic");
            previous_outputs = {red, green, blue, hsync_n, vsync_n, display_enable};
        end
    end

    task automatic restart_fault(input bit request_expected = 1'b1);
        @(negedge clk);
        fault_reset_n = 0;
        fault_frame = 0;
        fault_start = 0;
        fault_end = 0;
        fault_valid = 0;
        fault_dhires_enable = 0;
        fault_color_enable = 0;
        fault_line = 0;
        repeat (3) @(negedge clk);
        fault_reset_n = 1;
        if (request_expected) begin
            wait (fault_req);
            @(negedge clk);
        end
    endtask

    task automatic wait_fault_request;
        wait (fault_req);
        @(negedge clk);
    endtask

    task automatic respond_fault(input bit wide_enable, input bit colour_enable);
        if (!fault_req) $fatal(1, "fault response without a request");
        fault_dhires_enable = wide_enable;
        fault_color_enable = colour_enable;
        fault_valid = 1;
        @(negedge clk);
        fault_valid = 0;
    endtask

    initial begin : phase_one_tests
        bit expected_bit;
        bit [7:0] expected_byte;
        bit [3:0] expected_index;
        int byte_number;
        for (int wide = 0; wide < 2; wide++) begin
            unpack_wide = 1'(wide);
            for (int bit_number = 0; bit_number < 32; bit_number++) begin
                unpack_word = 32'd1 << bit_number;
                for (int sample = 0; sample < 28; sample++) begin
                    unpack_position = 5'(sample);
                    if (wide != 0) begin
                        expected_bit = bit_number == (sample / 7) * 8 + sample % 7;
                    end else begin
                        expected_bit = bit_number == ((sample < 14) ? 8 + sample / 2 : 24 + (sample - 14) / 2);
                    end
                    #0.002;
                    if (unpack_mono != expected_bit) $fatal(1, "walking-bit LCD packing mismatch");
                end
            end
        end
        for (int lower_half = 0; lower_half < 2; lower_half++) begin
            lores_lower_half = 1'(lower_half);
            for (int wide = 0; wide < 2; wide++) begin
                unpack_wide = 1'(wide);
                for (int selected_byte = 0; selected_byte < 4; selected_byte++) begin
                    for (int value = 0; value < 256; value++) begin
                        unpack_word = 32'h3ca569d2;
                        unpack_word[selected_byte * 8 +: 8] = 8'(value);
                        for (int sample = 0; sample < 28; sample++) begin
                            unpack_position = 5'(sample);
                            byte_number = wide != 0 ? sample / 7 : 1 + 2 * (sample / 14);
                            expected_byte = unpack_word[byte_number * 8 +: 8];
                            expected_index = 4'(int'(expected_byte) >> (4 * lower_half));
                            #0.002;
                            if (lores_probe_rgb != LORES_PALETTE[expected_index])
                                $fatal(1, "LORES byte/nibble/palette mismatch: wide=%0d half=%0d byte=%0d value=%02h position=%0d",
                                    wide, lower_half, selected_byte, value, sample);
                        end
                    end
                end
            end
        end
        repeat (4) @(negedge clk);
        reset_n = 1;
        restart_fault();
        repeat (8) begin
            @(negedge clk);
            if (!fault_req || fault_word != 0 || fault_fetch_line != 0)
                $fatal(1, "fault-probe request did not hold");
        end
        fault_frame = 1;
        @(negedge clk);
        fault_frame = 0;
        wait_fault_request();
        repeat (5) @(negedge clk);
        if (!fault_req || fault_word != 0 || fault_fetch_line != 0)
            $fatal(1, "stale request changed before its response");
        if (fault_write) $fatal(1, "stale frame response may write RAM");
        respond_fault(0, 0);
        wait (fault_req);
        @(negedge clk);
        if (fault_word != 0 || fault_fetch_line != 0 || fault_probe.bank_full != 0)
            $fatal(1, "stale frame did not restart at line zero");

        restart_fault(0);
        fault_valid = 1;
        @(negedge clk);
        fault_valid = 0;
        if (!fault_error) $fatal(1, "unsolicited response not diagnosed");

        restart_fault();
        respond_fault(0, 0);
        if (fault_req || fault_word != 1 || fault_error)
            $fatal(1, "first-edge response did not complete the request");
        fault_valid = 1;
        @(negedge clk);
        fault_valid = 0;
        if (!fault_error) $fatal(1, "duplicate response not diagnosed");

        for (int corrupt_enable = 0; corrupt_enable < 2; corrupt_enable++) begin
            restart_fault();
            for (int word_number = 0; word_number < 20; word_number++) begin
                wait_fault_request();
                if (int'(fault_word) != word_number) $fatal(1, "fault-probe word sequence");
                respond_fault(corrupt_enable == 0 && word_number == 1,
                              corrupt_enable == 1 && word_number == 1);
            end
            if (!fault_error || fault_probe.bank_full != 0)
                $fatal(1, "enable-corrupt line was published");
            fault_start = 1;
            @(negedge clk);
            fault_start = 0;
            if (!fault_underrun || fault_display) $fatal(1, "missing line not suppressed");
        end

        for (int wide_enable = 0; wide_enable < 2; wide_enable++) begin
            for (int colour_enable = 0; colour_enable < 2; colour_enable++) begin
                restart_fault();
                for (int word_number = 0; word_number < 20; word_number++) begin
                    wait_fault_request();
                    respond_fault(1'(wide_enable), 1'(colour_enable));
                end
                fault_start = 1;
                @(negedge clk);
                fault_start = 0;
                if (fault_error || !fault_display ||
                    fault_display_dhires_enable != 1'(wide_enable) ||
                    fault_display_color_enable != 1'(colour_enable))
                    $fatal(1, "independent line enables were not latched/published correctly");
            end
        end

        restart_fault();
        wait_fault_request();
        fault_start = 1;
        @(negedge clk);
        fault_start = 0;
        for (int word_number = 0; word_number < 20; word_number++) begin
            if (word_number != 0) wait_fault_request();
            respond_fault(0, 0);
        end
        if (fault_display) $fatal(1, "late line spliced into displayed pair");
        fault_end = 1;
        @(negedge clk);
        fault_end = 0;
        if (!fault_underrun) $fatal(1, "underrun was not sticky");

        wait (frames_checked == 1);
        @(negedge clk);
        sw_mixed = 1;
        wait (frames_checked == 2);
        @(negedge clk);
        strict_frame = 0;
        reset_n = 0;
        provider_enable = 0;
        repeat (5) @(negedge clk);
        reset_n = 1;
        wait (underrun);
        repeat (200) begin
            @(negedge clk);
            if ({red, green, blue} != 0) $fatal(1, "underrun did not produce black");
        end
        provider_enable = 1;
        wait (provider_pending);
        @(negedge clk);
        reset_n = 0;
        repeat (4) @(negedge clk);
        if (underrun || fetch_error || fetch_req || vga_pixel_ce || {red, green, blue} != 0)
            $fatal(1, "reset in flight did not clear state");
        strict_frame = 1;
        reset_n = 1;
        wait (frames_checked == 1);
        @(negedge clk);
        $display("PASS VGA unit %0d Hz: three healthy frames including mixed mode and reset recovery, raster/enables, 1792 packing probes, 114688 LORES probes, 40/80-column RGB444, both nibbles/all colours, all switch combinations, legacy mono/HGR/DHGR RGB, mixed text RGB at Apple line 160 / VGA rows 368..431, independent dhires/color metadata and mismatch rejection, ordered/replayed banks, backpressure, stale/late/malformed responses and underrun", CLOCK_HZ);
        $finish;
    end

    initial begin
        #100_000_000;
        $fatal(1, "VGA Phase 1 unit test timeout");
    end
endmodule
