`timescale 1ns/1ps
module apple_vga_mmu_tb #(
    parameter integer   CLOCK_HZ = 100_700_000,
    parameter integer   CL = 2
);
    localparam integer  PIXEL_DIV = (CLOCK_HZ == 100_700_000) ? 4 : 2;
    localparam integer  CPU_DIV   = 24 * PIXEL_DIV;
    localparam real     HALF_NS   = 500_000_000.0 / CLOCK_HZ;
    reg                 clk = 1'b0,
                        reset_n = 1'b0,
                        phase_enabled = 1'b0;
    wire                cpu_clk,
                        cpu_rise_ce,
                        cpu_fall_ce,
                        fetch_req,
                        video_valid,
                        hsync_n,
                        vsync_n,
                        display_enable,
                        underrun,
                        fetch_error;
    wire [7:0]          fetch_line,
                        cpu_rdata;
    wire [4:0]          fetch_word;
    wire [31:0]         video_data,
                        mmu_video_data;
    wire                dhires_enable,
                        color_enable;
    wire [3:0]          red,
                        green,
                        blue;
    wire [23:0]         translated_address = {9'd0, fetch_line, fetch_word, 2'b00};
    wire [23:0]         video_address;
    wire                mmu_phase = phase_enabled && cpu_clk;
    reg [23:0]          cpu_address = 24'h004004;
    wire                cpu_valid,
                        cpu_done,
                        mmu_video_valid,
                        phase_ready,
                        phase_overrun,
                        ready,
                        sd_clk,
                        cke,
                        cs,
                        ras,
                        cas,
                        we,
                        debug_refresh,
                        debug_active;
    wire [31:0]         dq;
    wire [12:0]         address;
    wire [1:0]          bank;
    wire [3:0]          dqm;
    wire                chip_clk,
                        chip_cke;
    wire [3:0]          chip_command;
    wire [12:0]         chip_address;
    wire [1:0]          chip_bank;
    wire [3:0]          chip_dqm;
    integer             refreshes,
                        maximum_refresh_gap,
                        ticks = 0,
                        accepted = 0,
                        completed = 0,
                        cpu_reads = 0,
                        cpu_misses = 0,
                        discarded_reads = 0,
                        maximum_video_latency = 0,
                        maximum_cpu_latency = 0,
                        largest_fill_time = 0,
                        line_fill_started = 0,
                        cpu_started = 0,
                        accepted_tick = 0;
    reg                 pending = 1'b0,
                        seen_phase = 1'b0,
                        last_phase = 1'b0,
                        fill_started_ready = 1'b0;
    reg [31:0]          expected_video;
    reg [7:0]           expected_cpu;

    always #(HALF_NS) clk = !clk;
    assign #0.4 chip_clk     = sd_clk;
    assign #1.6 chip_command = {cs, ras, cas, we};
    assign #1.6 chip_address = address;
    assign #1.6 chip_bank    = bank;
    assign #1.6 chip_dqm     = dqm;
    assign #1.6 chip_cke     = cke;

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
        .SW_TEXT          (1'b1),
        .SW_HIRES         (1'b1),
        .SW_MIXED         (1'b0),
        .vga_r            (red),
        .vga_g            (green),
        .vga_b            (blue),
        .vga_hsync_n      (hsync_n),
        .vga_vsync_n      (vsync_n),
        .vga_de           (display_enable),
        .v_blanking      (),
        .vga_pixel_ce     (),
        .video_underrun   (underrun),
        .fetch_error      (fetch_error)
    );

    apple_vga_mmu_adapter adapter (
        .clk                    (clk),
        .reset_n                (reset_n),
        .cpu_phase              (mmu_phase),
        .mmu_ready              (ready),
        .mmu_cpu_done           (cpu_done),
        .fetch_req              (fetch_req),
        .translated_video_addr  (translated_address),
        .translated_dhires_enable (fetch_line[0]),
        .translated_color_enable  (1'b0),
        .mmu_video_addr         (video_address),
        .mmu_video_rdata        (mmu_video_data),
        .mmu_video_rdata_valid  (mmu_video_valid),
        .video_data             (video_data),
        .video_data_valid       (video_valid),
        .dhires_enable          (dhires_enable),
        .color_enable           (color_enable)
    );

    sdram_mmu_bridge #
    (
        .CLOCK_HZ         (CLOCK_HZ),
        .POWERUP_DELAY_US (200),
        .CAS_LATENCY      (CL)
    ) mmu (
        .clk              (clk),
        .reset_n          (reset_n),
        .cpu_phase        (mmu_phase),
        .cpu_addr         (cpu_address),
        .cpu_sdram_n      (1'b0),
        .cpu_rw           (1'b1),
        .cpu_m1           (1'b0),
        .cpu_wdata        (8'd0),
        .cpu_rdata        (cpu_rdata),
        .cpu_rdata_valid  (cpu_valid),
        .cpu_done         (cpu_done),
        .video_addr       (video_address),
        .video_rdata      (mmu_video_data),
        .video_rdata_valid(mmu_video_valid),
        .phase_ready     (phase_ready),
        .phase_overrun   (phase_overrun),
        .SD_data         (dq),
        .SD_addr         (address),
        .SD_dqm          (dqm),
        .SD_ba           (bank),
        .SD_cs           (cs),
        .SD_we           (we),
        .SD_ras          (ras),
        .SD_cas          (cas),
        .SD_ready        (ready),
        .SD_clk          (sd_clk),
        .SD_cke          (cke),
        .DEBUG_refresh   (debug_refresh),
        .DEBUG_active    (debug_active)
    );

    sdram_device_model #
    (
        .PERIOD_NS      (2.0 * HALF_NS),
        .CL             (CL),
        .REFI_NS        (7812)
    ) ram (
        .clk                (chip_clk),
        .reset_n            (reset_n),
        .cke                (chip_cke),
        .command            (chip_command),
        .addr               (chip_address),
        .ba                 (chip_bank),
        .dqm                (chip_dqm),
        .dq                 (dq),
        .fpga_drive         (mmu.controller.oe_write),
        .runtime_refreshes  (refreshes),
        .max_refresh_gap    (maximum_refresh_gap)
    );

    function automatic [15:0] initial_halfword(input bit [23:0] byte_address);
        return 16'hc351 ^ byte_address[15:0] ^ {byte_address[23:16], byte_address[23:16]};
    endfunction

    function automatic [31:0] initial_word(input bit [23:0] byte_address);
        return {initial_halfword(byte_address + 24'd2), initial_halfword(byte_address)};
    endfunction

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) phase_enabled <= 1'b0;
        else if (ready && phase_ready && cpu_rise_ce) phase_enabled <= 1'b1;
    end

    always @(negedge clk) begin
        if (reset_n && cpu_done) cpu_address <= cpu_address ^ 24'h000400;
    end

    always @(posedge clk) begin : integrated_monitor
        bit [23:0] physical_cpu_address;
        bit [15:0] expected_cpu_halfword;
        if (reset_n) begin
            ticks++;
            if (ready && (!seen_phase || mmu_phase != last_phase)) begin
                seen_phase = 1;
                last_phase = mmu_phase;
                if (mmu_phase) begin
                    physical_cpu_address = cpu_address;
                    if (cpu_address[19:0] < 20'h20000)
                        physical_cpu_address = (cpu_address & 24'hf00000) |
                            ((cpu_address & 24'h00ffff) << 1) | 24'(!cpu_address[16]);
                    expected_cpu_halfword = initial_halfword(physical_cpu_address & 24'hfffffe);
                    expected_cpu = physical_cpu_address[0] ?
                        expected_cpu_halfword[15:8] : expected_cpu_halfword[7:0];
                    cpu_started = ticks;
                end
            end
            if (fetch_req && !pending && !video_valid) begin
                pending = 1;
                expected_video = initial_word(translated_address);
                accepted++;
                accepted_tick = ticks;
                if (fetch_word == 0) begin
                    line_fill_started = ticks;
                    fill_started_ready = ready;
                end
            end
            if (mmu_video_valid && !adapter.video_owned) discarded_reads++;
            if (video_valid) begin
                if (!pending || video_data != expected_video ||
                    dhires_enable != fetch_line[0] || color_enable)
                    $fatal(1, "MMU adapter returned an unsolicited or wrong packed word");
                if (ticks - accepted_tick > maximum_video_latency) maximum_video_latency = ticks - accepted_tick;
                if (fetch_word == 19 && fill_started_ready &&
                    ticks - line_fill_started > largest_fill_time)
                    largest_fill_time = ticks - line_fill_started;
                pending = 0;
                completed++;
            end
            if (cpu_done) begin
                if (!cpu_valid || cpu_rdata != expected_cpu) $fatal(1, "CPU miss data changed during VGA work");
                cpu_reads++;
                if (ticks - cpu_started > maximum_cpu_latency) maximum_cpu_latency = ticks - cpu_started;
            end
            if (mmu.dispatch && mmu.active_cpu) cpu_misses++;
            if (dut.write_enable && dut.display_valid && (dut.write_address >= 20) == dut.display_bank)
                $fatal(1, "integrated fill overwrote displayed bank");
            #0.002;
            if (underrun || fetch_error) $fatal(1, "integrated VGA underrun/protocol error");
            if (phase_overrun) $fatal(1, "fixed CPU half-phase deadline exceeded at %0d Hz tick %0d", CLOCK_HZ, ticks);
        end
    end

    initial begin
        repeat (5) @(negedge clk);
        reset_n = 1;
        wait (dut.frame_start);
        @(negedge clk);
        if (accepted != 3840 || completed != 3840 || pending || cpu_reads < 10000 ||
            cpu_misses != cpu_reads || discarded_reads < 1000 || refreshes < 100)
            $fatal(1, "incomplete integrated coverage counts: accepted=%0d completed=%0d CPU=%0d misses=%0d idle=%0d refresh=%0d",
                accepted, completed, cpu_reads, cpu_misses, discarded_reads, refreshes);
        if (largest_fill_time >= 800 * PIXEL_DIV)
            $fatal(1, "bank refill missed one-line-ahead publication budget");
        $display("PASS VGA Phase 1 MMU %0d Hz: %0d packed reads, %0d CPU conflict misses, %0d discarded idle reads, %0d refreshes, max CPU=%0d clocks, bank fill=%0d/%0d clocks; Phase 2 deferred",
            CLOCK_HZ, completed, cpu_reads, discarded_reads, refreshes,
            maximum_cpu_latency, largest_fill_time, 800 * PIXEL_DIV);
        $finish;
    end

    initial begin
        #30_000_000;
        $fatal(1, "VGA/MMU integration timeout");
    end
endmodule
