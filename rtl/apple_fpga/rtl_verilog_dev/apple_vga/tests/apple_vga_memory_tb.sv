`timescale 1ns/1ps
module apple_vga_memory_tb #(
    parameter integer   CLOCK_HZ = 100_700_000,
    parameter integer   CL = 2
);
    localparam integer  PIXEL_DIV = (CLOCK_HZ == 100_700_000) ? 4 : 2;
    localparam integer  CPU_DIV = 24 * PIXEL_DIV;
    localparam integer  SCENARIOS = 22;
    localparam real     HALF_NS = 500_000_000.0 / CLOCK_HZ;
    localparam [19:0]   CPU_BOUNDARIES [0:5] = '{
        20'h00000, 20'h0ffff, 20'h10000, 20'h1ffff, 20'h20000, 20'hfffff
    };
    reg                 clk = 1'b0,
                        reset_n = 1'b0,
                        sw_text = 1'b1,
                        sw_hires = 1'b0,
                        sw_mixed = 1'b0,
                        sw_page2 = 1'b0,
                        sw_altchar = 1'b0,
                        sw_80col = 1'b0,
                        cpu_rw = 1'b1,
                        cpu_m1 = 1'b0,
                        directed_cpu = 1'b0;
    reg                 dhires_enable = 1'b0,
                        color_enable = 1'b1;
    reg [3:0]          mem_instance = 4'd0;
    reg [23:0]         cpu_addr = 24'h004004;
    reg [7:0]          cpu_wdata = 8'd0;
    wire [7:0]         cpu_rdata;
    wire                cpu_clk, cpu_rise_ce, cpu_fall_ce, cpu_ready,
                        cpu_valid, cpu_done, phase_ready, phase_overrun,
                        underrun, fetch_error, hsync_n, vsync_n, display_enable,
                        vga_pixel_ce,
                        sd_clk, cke, cs, ras, cas, we, ready, debug_refresh, debug_active;
    wire [3:0]         red, green, blue;
    wire [31:0]        dq;
    wire [12:0]        address;
    wire [1:0]         bank;
    wire [3:0]          dqm;
    wire                chip_clk, chip_cke;
    wire [3:0]         chip_command;
    wire [12:0]        chip_address;
    wire [1:0]         chip_bank;
    wire [3:0]          chip_dqm;
    reg [7:0]          reference_rom [0:4095];
    bit [7:0]          written_bytes [int unsigned];
    reg [7:0]          probe_line = 8'd0;
    reg [4:0]          probe_word = 5'd0;
    reg [3:0]          probe_instance = 4'd0;
    reg                 probe_page2 = 1'b0, probe_hires = 1'b0, probe_text = 1'b0;
    wire [23:0]        probe_address;
    wire [2:0]         probe_char_line;
    integer             refreshes, maximum_refresh_gap,
                        master_ticks = 0, pixel_count = 0, frames_checked = 0,
                        cpu_periods = 0, requests = 0, raw_results = 0,
                        rendered_results = 0, rom_reads = 0, cpu_operations = 0,
                        cpu_misses = 0, cpu_hits = 0, discarded_reads = 0,
                        line_fill_started = 0, largest_fill_time = 0,
                        mixed_pixel_checks = 0, boundary_prefetches = 0;
    integer             requested_words [0:191];
    integer             row_replays [0:191];
    reg                 pending = 1'b0, raw_received = 1'b0,
                        fill_started_ready = 1'b0, request_active = 1'b0,
                        expected_cpu_read = 1'b1,
                        expected_instruction = 1'b0;
    integer             instruction_hits = 0, data_hits = 0;
    integer             flash_frames_seen = 0;
    bit                 previous_flash_vsync_n = 1;
    reg [12:0]         held_request;
    reg [31:0]         expected_raw, expected_rendered;
    reg [23:0]         expected_cpu_address;
    reg [7:0]          expected_cpu_data;
    reg [14:0]         previous_outputs = 15'd6;
    reg [1:0]          expected_hsync = 2'b11, expected_vsync = 2'b11, expected_de = 2'b00;
    reg [1:0]          mixed_rgb_valid = 2'b00;
    reg [11:0]         mixed_rgb_pipe [0:1];

    always #(HALF_NS) clk = !clk;
    assign #0.4 chip_clk = sd_clk;
    assign #1.6 chip_command = {cs, ras, cas, we};
    assign #1.6 chip_address = address;
    assign #1.6 chip_bank = bank;
    assign #1.6 chip_dqm = dqm;
    assign #1.6 chip_cke = cke;

    apple_vga_memory #(
        .CLOCK_HZ               (CLOCK_HZ),
        .POWERUP_DELAY_US       (200),
        .CAS_LATENCY            (CL),
        .CHAR_ROM_FILE          ("verilog/apple_vga/charmap.hex")
    ) dut (
        .clk                    (clk),
        .reset_n                (reset_n),
        .SW_HIRES               (sw_hires),
        .SW_TEXT                (sw_text),
        .SW_MIXED               (sw_mixed),
        .SW_ALTCHAR             (sw_altchar),
        .SW_80COL               (sw_80col),
        .SW_PAGE2               (sw_page2),
        .dhires_enable          (dhires_enable),
        .color_enable           (color_enable),
        .mem_instance           (mem_instance),
        .cpu_clk                (cpu_clk),
        .cpu_rise_ce            (cpu_rise_ce),
        .cpu_fall_ce            (cpu_fall_ce),
        .cpu_ready              (cpu_ready),
        .cpu_addr               (cpu_addr),
        .cpu_sdram_n            (1'b0),
        .cpu_rw                 (cpu_rw),
        .cpu_m1                 (cpu_m1),
        .cpu_wdata              (cpu_wdata),
        .cpu_rdata              (cpu_rdata),
        .cpu_rdata_valid        (cpu_valid),
        .cpu_done               (cpu_done),
        .phase_ready            (phase_ready),
        .phase_overrun          (phase_overrun),
        .vga_r                  (red),
        .vga_g                  (green),
        .vga_b                  (blue),
        .vga_hsync_n            (hsync_n),
        .vga_vsync_n            (vsync_n),
        .vga_de                 (display_enable),
        .v_blanking      (),
        .vga_pixel_ce           (vga_pixel_ce),
        .video_underrun         (underrun),
        .fetch_error            (fetch_error),
        .SD_data                (dq),
        .SD_addr                (address),
        .SD_dqm                 (dqm),
        .SD_ba                  (bank),
        .SD_cs                  (cs),
        .SD_we                  (we),
        .SD_ras                 (ras),
        .SD_cas                 (cas),
        .SD_ready               (ready),
        .SD_clk                 (sd_clk),
        .SD_cke                 (cke),
        .DEBUG_refresh          (debug_refresh),
        .DEBUG_active           (debug_active)
    );

    video_addr_gen address_probe (
        .fetch_apple_line       (probe_line),
        .fetch_word             (probe_word),
        .SW_PAGE2               (probe_page2),
        .SW_HIRES_eff           (probe_hires),
        .SW_TEXT_eff            (probe_text),
        .mem_instance           (probe_instance),
        .video_logical_addr     (probe_address),
        .video_char_line        (probe_char_line)
    );

    sdram_device_model #(
        .PERIOD_NS              (2.0 * HALF_NS),
        .CL                     (CL),
        .REFI_NS                (7812)
    ) ram (
        .clk                    (chip_clk),
        .reset_n                (reset_n),
        .cke                    (chip_cke),
        .command                (chip_command),
        .addr                   (chip_address),
        .ba                     (chip_bank),
        .dqm                    (chip_dqm),
        .dq                     (dq),
        .fpga_drive             (dut.u_mmu.controller.oe_write),
        .runtime_refreshes      (refreshes),
        .max_refresh_gap        (maximum_refresh_gap)
    );

    function automatic [23:0] video_address(input int line_number, input int word_number,
                                            input bit page2, input bit hires, input int instance_number);
        int apple_address, row_number;
        row_number = line_number / 8;
        apple_address = (row_number % 8) * 128 + (row_number / 8) * 40 + 2 * word_number;
        if (hires) apple_address += (page2 ? 16384 : 8192) + (line_number % 8) * 1024;
        else apple_address += page2 ? 2048 : 1024;
        return 24'(instance_number * 1048576 + 2 * apple_address);
    endfunction

    function automatic [23:0] cpu_physical(input bit [23:0] logical_address);
        int region_offset;
        region_offset = int'(logical_address) % 1048576;
        if (region_offset >= 131072) return logical_address;
        return (logical_address & 24'hf00000) +
               24'(2 * (region_offset % 65536) + (region_offset < 65536 ? 1 : 0));
    endfunction

    function automatic [7:0] memory_byte(input bit [23:0] physical_address);
        bit [15:0] halfword;
        if (written_bytes.exists(int'(physical_address))) return written_bytes[int'(physical_address)];
        halfword = 16'hc351 ^ {physical_address[15:1], 1'b0} ^
                   {physical_address[23:16], physical_address[23:16]};
        return physical_address[0] ? halfword[15:8] : halfword[7:0];
    endfunction

    function automatic [31:0] memory_word(input bit [23:0] physical_address);
        return {memory_byte(physical_address + 24'd3), memory_byte(physical_address + 24'd2),
                memory_byte(physical_address + 24'd1), memory_byte(physical_address)};
    endfunction

    function automatic bit hires_line(input int line_number);
        return sw_hires && !(sw_mixed && line_number >= 160);
    endfunction

    function automatic bit text_line(input int line_number);
        return (sw_text && !sw_hires) || (sw_mixed && line_number >= 160);
    endfunction

    function automatic bit wide_line(input int line_number);
        if (sw_text || (sw_mixed && line_number >= 160)) return sw_80col;
        return dhires_enable;
    endfunction

    function automatic [31:0] rendered_word(input bit [31:0] raw_word, input int line_number);
        bit [31:0] result;
        bit [7:0] character;
        int address_number;
        if (!text_line(line_number)) return raw_word;
        for (int byte_number = 0; byte_number < 4; byte_number++) begin
            character = raw_word[byte_number * 8 +: 8];
            address_number = (sw_altchar ? 2048 : 0) +
                             ((character[7] && !dut.flash_clk) ? 1024 : 0) +
                             ((character[6] && (character[7] || sw_altchar)) ? 512 : 0) +
                             (int'(character) % 64) * 8 + line_number % 8;
            result[byte_number * 8 +: 8] = reference_rom[address_number];
        end
        return result;
    endfunction

    always @(negedge clk) begin
        if (reset_n && cpu_done && !directed_cpu) cpu_addr <= cpu_addr ^ 24'h000400;
    end

    always @(posedge clk) begin : controller_monitor
        bit sampled_pixel, expected_hs, expected_vs, expected_active;
        bit check_mixed_rgb;
        bit [11:0] source_mixed_rgb, expected_mixed_rgb;
        bit [31:0] expected_replay;
        bit [23:0] translated_cpu;
        int horizontal, vertical, image_x, byte_number, bit_number;
        if (!reset_n) begin
            master_ticks = 0;
            flash_frames_seen = 0;
            previous_flash_vsync_n = 1;
            pixel_count = 0;
            frames_checked = 0;
            cpu_periods = 0;
            requests = 0;
            raw_results = 0;
            rendered_results = 0;
            rom_reads = 0;
            cpu_operations = 0;
            cpu_misses = 0;
            cpu_hits = 0;
            discarded_reads = 0;
            largest_fill_time = 0;
            mixed_pixel_checks = 0;
            boundary_prefetches = 0;
            mixed_rgb_valid = 2'b00;
            mixed_rgb_pipe[0] = 12'd0;
            mixed_rgb_pipe[1] = 12'd0;
            pending = 0;
            raw_received = 0;
            request_active = 0;
            expected_hsync = 2'b11;
            expected_vsync = 2'b11;
            expected_de = 2'b00;
            previous_outputs = 15'd6;
            for (int line_number = 0; line_number < 192; line_number++) begin
                requested_words[line_number] = 0;
                row_replays[line_number] = 0;
            end
        end else begin
            master_ticks++;
            if (previous_flash_vsync_n && !vsync_n) flash_frames_seen++;
            previous_flash_vsync_n = vsync_n;
            sampled_pixel = dut.u_vga.pixel_ce;
            if (sampled_pixel != (master_ticks % PIXEL_DIV == 0) ||
                cpu_rise_ce != (master_ticks % CPU_DIV == 0) ||
                cpu_fall_ce != (master_ticks % CPU_DIV == CPU_DIV / 2))
                $fatal(1, "wrapper clock-enable cadence mismatch");
            if (cpu_rise_ce) cpu_periods++;
            if (cpu_ready && !ready) $fatal(1, "CPU released before SDRAM startup");
            if (request_active && (!dut.fetch_req ||
                {dut.fetch_apple_line, dut.fetch_word} != held_request))
                $fatal(1, "wrapper request changed before glyph/bypass completion");
            request_active = dut.fetch_req && !dut.rendered_video_valid;
            held_request = {dut.fetch_apple_line, dut.fetch_word};
            if (dut.fetch_req && !pending && !dut.rendered_video_valid) begin
                if (dut.fetch_apple_line > 191 || dut.fetch_word > 19)
                    $fatal(1, "wrapper fetch coordinate out of range");
                if (frames_checked == 0 && int'(dut.fetch_word) != requested_words[dut.fetch_apple_line])
                    $fatal(1, "wrapper fetch repeated/skipped a word");
                requested_words[dut.fetch_apple_line]++;
                requests++;
                pending = 1;
                raw_received = 0;
                expected_raw = memory_word(video_address(int'(dut.fetch_apple_line), int'(dut.fetch_word),
                    sw_page2, hires_line(int'(dut.fetch_apple_line)), int'(mem_instance)));
                if (dut.translated_address != video_address(int'(dut.fetch_apple_line), int'(dut.fetch_word),
                    sw_page2, hires_line(int'(dut.fetch_apple_line)), int'(mem_instance)) ||
                    dut.video_char_line != (text_line(int'(dut.fetch_apple_line)) ? dut.fetch_apple_line[2:0] : 3'd0))
                    $fatal(1, "mixed address/glyph-row mismatch at Apple line %0d", dut.fetch_apple_line);
                expected_rendered = rendered_word(expected_raw, int'(dut.fetch_apple_line));
                if (sw_mixed && dut.fetch_apple_line == 160 && dut.fetch_word == 0 &&
                    dut.u_vga.apple_line < 160) boundary_prefetches++;
                if (dut.fetch_word == 0) begin
                    line_fill_started = master_ticks;
                    fill_started_ready = ready;
                end
            end
            if (dut.raw_video_valid) begin
                if (!pending || raw_received || dut.raw_video_data != expected_raw)
                    $fatal(1, "wrong/duplicate raw SDRAM word in wrapper: got=%08h expected=%08h",
                        dut.raw_video_data, expected_raw);
                raw_received = 1;
                raw_results++;
            end
            if (dut.rendered_video_valid) begin
                if (!pending || !raw_received || dut.rendered_video_data != expected_rendered ||
                    dut.rendered_dhires_enable != wide_line(int'(dut.fetch_apple_line)) ||
                    dut.rendered_color_enable != (text_line(int'(dut.fetch_apple_line)) ? 1'b0 : color_enable))
                    $fatal(1, "wrong/unsolicited rendered wrapper word: got=%08h expected=%08h",
                        dut.rendered_video_data, expected_rendered);
                pending = 0;
                rendered_results++;
                if (dut.fetch_word == 19 && fill_started_ready && master_ticks - line_fill_started > largest_fill_time)
                    largest_fill_time = master_ticks - line_fill_started;
            end
            if (dut.u_text.char_rom_rden) rom_reads++;
            if (dut.mmu_video_valid && !dut.u_adapter.video_owned) discarded_reads++;
            if (dut.u_mmu.capture_phase && dut.mmu_phase) begin
                translated_cpu = cpu_physical(cpu_addr);
                if (dut.u_mmu.cpu_physical_addr != translated_cpu)
                    $fatal(1, "CPU address interleave mismatch at %06h", cpu_addr);
                expected_cpu_address = translated_cpu;
                expected_cpu_read = cpu_rw;
                expected_instruction = cpu_rw && cpu_m1;
                expected_cpu_data = cpu_rw ? memory_byte(translated_cpu) : cpu_wdata;
            end
            if (cpu_done) begin
                if (dut.u_mmu.active_instruction != expected_instruction)
                    $fatal(1, "wrapper lost instruction/data selection");
                if (cpu_valid != expected_cpu_read || (cpu_valid && cpu_rdata != expected_cpu_data))
                    $fatal(1, "CPU read/write/lane mismatch at physical %06h: got=%02h expected=%02h",
                        expected_cpu_address, cpu_rdata, expected_cpu_data);
                if (!expected_cpu_read) written_bytes[int'(expected_cpu_address)] = expected_cpu_data;
                cpu_operations++;
            end
            if (dut.u_mmu.dispatch && dut.u_mmu.active_cpu) cpu_misses++;
            if (dut.u_mmu.cpu_memory && dut.u_mmu.cache_done && dut.u_mmu.cache_hit) begin
                cpu_hits++;
                if (dut.u_mmu.active_instruction) instruction_hits++;
                else data_hits++;
            end
            if (dut.u_vga.write_enable && dut.u_vga.display_valid &&
                (dut.u_vga.write_address >= 20) == dut.u_vga.display_bank)
                $fatal(1, "wrapper fill overwrote displayed bank");
            if (sampled_pixel) begin
                horizontal = pixel_count % 800;
                vertical = pixel_count / 800;
                if (int'(dut.u_vga.h_count) != horizontal || int'(dut.u_vga.v_count) != vertical)
                    $fatal(1, "wrapper raster counter mismatch");
                if (vertical >= 48 && vertical < 432 &&
                    int'(dut.u_vga.apple_line) != (vertical - 48) / 2)
                    $fatal(1, "wrapper Apple line mapping mismatch");
                expected_hs = expected_hsync[1];
                expected_vs = expected_vsync[1];
                expected_active = expected_de[1];
                expected_hsync = {expected_hsync[0], !(horizontal >= 656 && horizontal < 752)};
                expected_vsync = {expected_vsync[0], !(vertical >= 490 && vertical < 492)};
                expected_de = {expected_de[0], horizontal < 640 && vertical < 480};
                if (horizontal == 0 && vertical >= 48 && vertical < 432)
                    row_replays[(vertical - 48) / 2]++;
                source_mixed_rgb = 12'd0;
                if (dut.u_vga.image_active && dut.u_vga.display_valid) begin
                    if (dut.u_vga.display_dhires_enable != wide_line(int'(dut.u_vga.apple_line)))
                        $fatal(1, "display width mismatch at Apple line %0d, raster x=%0d",
                            dut.u_vga.apple_line, horizontal);
                    expected_replay = rendered_word(memory_word(video_address(int'(dut.u_vga.apple_line),
                        int'(dut.u_vga.word_index), sw_page2,
                        hires_line(int'(dut.u_vga.apple_line)), int'(mem_instance))),
                        int'(dut.u_vga.apple_line));
                    if (dut.u_vga.current_word != expected_replay)
                        $fatal(1, "wrapper lost/misrendered packed word during synchronous replay");
                    if (sw_mixed && vertical >= 368) begin
                        image_x = horizontal - 40;
                        byte_number = sw_80col ? (image_x % 28) / 7 : 1 + 2 * ((image_x % 28) / 14);
                        bit_number = sw_80col ? image_x % 7 : (image_x % 14) / 2;
                        source_mixed_rgb = expected_replay[byte_number * 8 + bit_number] ? 12'hfff : 12'h000;
                        mixed_pixel_checks++;
                    end
                end
                check_mixed_rgb = mixed_rgb_valid[1];
                expected_mixed_rgb = mixed_rgb_pipe[1];
                mixed_rgb_valid = {mixed_rgb_valid[0], sw_mixed &&
                    horizontal >= 40 && horizontal < 600 && vertical >= 368 && vertical < 432};
                mixed_rgb_pipe[1] = mixed_rgb_pipe[0];
                mixed_rgb_pipe[0] = source_mixed_rgb;
                if (pixel_count == 419999) begin
                    if (cpu_periods != 17500 || master_ticks != 420000 * PIXEL_DIV)
                        $fatal(1, "wrapper frame/CPU period mismatch");
                    if (frames_checked == 0) begin
                        if (requests != 3840 || raw_results != 3840 || rendered_results != 3840 || pending ||
                            rom_reads != ((sw_text && !sw_hires) ? 15360 : (sw_mixed ? 2560 : 0)))
                            $fatal(1, "incomplete wrapper transaction/ROM counts: requests=%0d raw=%0d rendered=%0d ROM=%0d",
                                requests, raw_results, rendered_results, rom_reads);
                        if (mixed_pixel_checks != (sw_mixed ? 560 * 64 : 0) ||
                            boundary_prefetches != (sw_mixed ? 1 : 0))
                            $fatal(1, "mixed boundary prefetch or doubled text-band coverage incomplete");
                        for (int line_number = 0; line_number < 192; line_number++) begin
                            if (requested_words[line_number] != 20 || row_replays[line_number] != 2)
                                $fatal(1, "wrapper source line was not fetched once/replayed twice");
                        end
                    end
                    frames_checked++;
                    pixel_count = 0;
                    master_ticks = 0;
                    cpu_periods = 0;
                end else pixel_count++;
            end
            #0.002;
            if (vga_pixel_ce != sampled_pixel)
                $fatal(1, "wrapper public pixel enable did not mark the settled output update");
            if (dut.flash_clk != 1'((flash_frames_seen / 15) % 2))
                $fatal(1, "flash state did not divide VGA frames by 30");
            if (sampled_pixel) begin
                if ({hsync_n, vsync_n, display_enable} != {expected_hs, expected_vs, expected_active})
                    $fatal(1, "wrapper registered sync/DE mismatch");
                if (check_mixed_rgb && {red, green, blue} != expected_mixed_rgb)
                    $fatal(1, "mixed glyph RGB mismatch at raster %0d,%0d: got=%03h expected=%03h",
                        horizontal, vertical, {red, green, blue}, expected_mixed_rgb);
            end else if ({red, green, blue, hsync_n, vsync_n, display_enable} != previous_outputs)
                $fatal(1, "wrapper outputs changed outside pixel enable");
            if (underrun || fetch_error || phase_overrun)
                $fatal(1, "wrapper underrun, fetch error or CPU phase overrun at %0d Hz", CLOCK_HZ);
            if (debug_refresh && debug_active) $fatal(1, "wrapper refresh/active flags overlap");
            previous_outputs = {red, green, blue, hsync_n, vsync_n, display_enable};
        end
    end

    task automatic cpu_transaction(input bit [23:0] logical_address, input bit read_operation,
                                    input bit [7:0] write_data, input bit instruction = 0);
        @(negedge clk);
        while (cpu_clk) @(negedge clk);
        cpu_addr = logical_address;
        cpu_rw = read_operation;
        cpu_m1 = instruction;
        cpu_wdata = write_data;
        wait (cpu_done);
        @(negedge clk);
    endtask

    initial begin : integration_tests
        bit [23:0] logical_address;
        int address_checks, boundary_operations;
        $readmemh("verilog/apple_vga/charmap.hex", reference_rom);
        address_checks = 0;
        boundary_operations = 0;
        for (int instance_number = 0; instance_number < 16; instance_number++) begin
            probe_instance = 4'(instance_number);
            for (int page = 0; page < 2; page++) begin
                probe_page2 = 1'(page);
                for (int hires = 0; hires < 2; hires++) begin
                    probe_hires = 1'(hires);
                    for (int text_mode = 0; text_mode < 2; text_mode++) begin
                        probe_text = 1'(text_mode);
                        for (int line_number = 0; line_number < 192; line_number++) begin
                            probe_line = 8'(line_number);
                            for (int word_number = 0; word_number < 20; word_number++) begin
                                probe_word = 5'(word_number);
                                #0.002;
                                if (probe_address != video_address(line_number, word_number, 1'(page),
                                                                  1'(hires), instance_number) ||
                                    probe_char_line != (text_mode != 0 ? 3'(line_number % 8) : 3'd0))
                                    $fatal(1, "video address/character-row mismatch region=%0d page=%0d hires=%0d line=%0d word=%0d",
                                        instance_number, page, hires, line_number, word_number);
                                address_checks++;
                            end
                        end
                    end
                end
            end
        end
        for (int scenario = 0; scenario < SCENARIOS; scenario++) begin
            @(negedge clk);
            reset_n = 0;
            sw_text = scenario < 2 || scenario == 5;
            sw_hires = scenario >= 3;
            sw_mixed = scenario >= 6;
            sw_page2 = 1'(scenario % 2);
            sw_altchar = 1'(scenario % 2);
            mem_instance = scenario == 5 ? 4'hf : 4'(scenario * 3);
            sw_80col = scenario == 1 || scenario == 3;
            // Opposite input widths prove that each mode uses its own switch.
            dhires_enable = scenario == 0 || scenario == 2 || scenario == 4 || scenario == 5;
            color_enable = scenario == 0 || scenario == 1 || scenario == 3 || scenario == 4;
            if (sw_mixed) begin
                // Every TEXT/HIRES combination and all four independent widths.
                sw_text = (scenario - 6) / 8 != 0;
                sw_hires = (scenario - 6) / 4 % 2 != 0;
                dhires_enable = 1'((scenario - 6) / 2);
                sw_80col = 1'(scenario % 2);
                color_enable = 1;
            end
            cpu_addr = {mem_instance, 20'h04004};
            cpu_rw = 1;
            repeat (5) @(negedge clk);
            reset_n = 1;
            // Exercise both flash phases and a full 30-frame period using
            // the actual raster, SDRAM reads and character-ROM rendering.
            wait (frames_checked == (scenario == 0 ? 31 : 1));
            @(negedge clk);
            if (!cpu_ready || cpu_operations < 10000 || cpu_misses != cpu_operations ||
                discarded_reads < 1000 || refreshes < 100 || largest_fill_time >= 800 * PIXEL_DIV)
                $fatal(1, "wrapper phase/refill/refresh coverage incomplete");
            $display("PASS VGA memory %0d Hz scenario=%0d region=%h text=%0d hires=%0d mixed=%0d 80col=%0d dhires=%0d color=%0d page=%0d: frames=%0d raw/rendered words=%0d/%0d ROM=%0d CPU misses=%0d refreshes=%0d max refresh gap=%0d ns bank fill=%0d/%0d clocks",
                CLOCK_HZ, scenario, mem_instance, sw_text, sw_hires, sw_mixed, sw_80col, dhires_enable, color_enable, sw_page2,
                frames_checked, raw_results, rendered_results, rom_reads, cpu_misses, refreshes,
                maximum_refresh_gap, largest_fill_time, 800 * PIXEL_DIV);
            if (scenario < SCENARIOS - 1) begin
                if (sw_text && !sw_hires) wait (dut.u_text.char_rom_rden);
                else wait (dut.u_adapter.video_owned);
                @(negedge clk);
                reset_n = 0;
                repeat (4) @(negedge clk);
                if (cpu_ready || underrun || fetch_error || phase_overrun || dut.fetch_req ||
                    dut.rendered_video_valid || vga_pixel_ce || dut.flash_clk || {red, green, blue} != 0)
                    $fatal(1, "wrapper reset in flight did not clear output/ownership state");
            end
        end
        directed_cpu = 1;
        for (int instance_number = 0; instance_number < 16; instance_number++) begin
            for (int boundary = 0; boundary < 6; boundary++) begin
                logical_address = {4'(instance_number), CPU_BOUNDARIES[boundary]};
                cpu_transaction(logical_address, 0, 8'(instance_number * 17 + boundary * 29));
                for (int cache_number = 0; cache_number < 2; cache_number++) begin
                    cpu_transaction(logical_address, 1, 0, 1'(cache_number));
                    cpu_transaction(logical_address, 1, 0, 1'(cache_number));
                end
                boundary_operations += 5;
            end
        end
        if (instruction_hits < 96 || data_hits < 96)
            $fatal(1, "CPU boundary readbacks did not exercise both caches");
        $display("PASS VGA memory %0d Hz Phase 1: %0d arithmetic address probes across all 16 MiB, 52 healthy frames across twenty-two mode/page/region cases including a full 30-frame flash cycle and all mixed TEXT/HIRES and independent text/graphics width combinations, line-160 prefetch/address/glyph/RGB/width boundary, ordered four-byte glyph conversion, synchronous replay, raster/public pixel enable, reset recovery, %0d CPU boundary write/read/hit operations, idle-result filtering and real SDRAM refresh; FPGA inference/timing unverified",
            CLOCK_HZ, address_checks, boundary_operations);
        $finish;
    end

    initial begin
        #1_000_000_000;
        $fatal(1, "VGA memory integration timeout");
    end
endmodule
