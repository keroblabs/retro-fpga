`timescale 1ns/1ps
// Exercise the address translator before the existing cache/shuffle/SDRAM
// path. Video uses the same physical addresses as apple_vga_memory.
module mmu_memory_tb #(
    parameter integer CLOCK_HZ = 100_700_000
);
    localparam real HALF_NS = 500_000_000.0 / CLOCK_HZ;
    reg clk = 0, reset_n = 0, phase = 0;
    reg [23:0] address = 0;
    reg read_access = 1;
    reg [7:0] wdata = 0;
    reg ramrd = 0, ramwr = 0, altzp = 0;
    reg lc_bank2 = 1, lc_read = 0, lc_write = 0;
    reg [6:0] tkworks = 0;
    wire [23:0] translated, video_address;
    wire sdram_n, ram_n, rom_n, iosel_n, iostb_n, io_n, boot_n;
    wire [2:0] char_line;
    wire [7:0] rdata;
    wire [31:0] video_data, dq;
    wire valid, done, video_valid, phase_ready, overrun, ready;
    wire [12:0] sd_address;
    wire [1:0] bank;
    wire [3:0] dqm;
    wire cs, ras, cas, we, sd_clk, cke, debug_refresh, debug_active;
    bit verify_video = 0;
    integer transactions = 0;
    always #(HALF_NS) clk = ~clk;

    mmu_addr map (
        .CLK(clk), .ADDR(address), .EXP16_BANK(lc_bank2), .EXP16_WRITE(lc_write), .EXP16_RAM(lc_read),
        .SW_RAMRD(ramrd), .SW_RAMWR(ramwr), .SW_80STORE(1'b0), .SW_HIRES(1'b0),
        .SW_PAGE2(1'b0), .SW_ALTZP(altzp), .SW_SLOTXROM(1'b0), .SW_SLOT3ROM(1'b1),
        .SW_BANK_SEL(tkworks), .SW_BOOTLDR(1'b0), .PHI_0(phase), .RESET(reset_n),
        .CPU_RW(read_access), .RAM_EN_N(ram_n), .ROM_EN_N(rom_n), .IOSEL_N(iosel_n),
        .IOSTB_N(iostb_n), .C0XX_N(io_n), .SDRAM_N(sdram_n), .BOOTLDR_N(boot_n), .MEM_ADDR_OUT(translated)
    );
    video_addr_gen video_map (
        .fetch_apple_line(8'd0), .fetch_word(5'd0), .SW_PAGE2(1'b0),
        .SW_HIRES_eff(1'b0), .SW_TEXT_eff(1'b1), .mem_instance(4'd0),
        .video_logical_addr(video_address), .video_char_line(char_line)
    );
    sdram_mmu_bridge #(.CLOCK_HZ(CLOCK_HZ), .CACHE_INDEX_BITS(2)) memory (
        .clk(clk), .reset_n(reset_n), .cpu_phase(phase), .cpu_addr(translated), .cpu_sdram_n(sdram_n),
        .cpu_rw(read_access), .cpu_m1(1'b0), .cpu_wdata(wdata),
        .cpu_rdata(rdata), .cpu_rdata_valid(valid), .cpu_done(done),
        .video_addr(video_address), .video_rdata(video_data), .video_rdata_valid(video_valid),
        .phase_ready(phase_ready), .phase_overrun(overrun), .SD_data(dq),
        .SD_addr(sd_address), .SD_dqm(dqm), .SD_ba(bank), .SD_cs(cs), .SD_we(we),
        .SD_ras(ras), .SD_cas(cas), .SD_ready(ready), .SD_clk(sd_clk), .SD_cke(cke),
        .DEBUG_refresh(debug_refresh), .DEBUG_active(debug_active)
    );
    wire chip_clk, chip_cke;
    wire [3:0] chip_command, chip_dqm;
    wire [12:0] chip_address;
    wire [1:0] chip_bank;
    assign #0.4 chip_clk = sd_clk;
    assign #1.6 chip_command = {cs, ras, cas, we};
    assign #1.6 chip_address = sd_address;
    assign #1.6 chip_bank = bank;
    assign #1.6 chip_dqm = dqm;
    assign #1.6 chip_cke = cke;
    integer refreshes, max_gap;
    sdram_device_model #(.PERIOD_NS(2.0 * HALF_NS)) ram (
        .clk(chip_clk), .reset_n(reset_n), .cke(chip_cke), .command(chip_command),
        .addr(chip_address), .ba(chip_bank), .dqm(chip_dqm), .dq(dq),
        .fpga_drive(memory.controller.oe_write), .runtime_refreshes(refreshes),
        .max_refresh_gap(max_gap)
    );

    task automatic access_memory(input bit [23:0] a, input bit rd, input bit [7:0] value);
        @(negedge clk);
        address = a;
        read_access = rd;
        wdata = value;
        @(negedge clk);
        if (ram_n && rom_n) $fatal(1, "attempt to send a non-SDRAM access to bridge");
        phase = 1;
        do @(negedge clk); while (!done);
        if (rd && (!valid || rdata !== value))
            $fatal(1, "CPU %06h -> %06h: got %02h, expected %02h", a, translated, rdata, value);
        if (overrun) $fatal(1, "CPU phase overrun");
        do @(negedge clk); while (!phase_ready);
        phase = 0;
        do @(negedge clk); while (!video_valid);
        if (verify_video && video_data !== 32'h33441122)
            $fatal(1, "packed video mismatch: %08h", video_data);
        do @(negedge clk); while (!phase_ready);
        transactions++;
    endtask

    initial begin
        repeat (4) @(negedge clk);
        reset_n = 1;
        wait (ready && phase_ready);
        // Four byte lanes must match the VGA's AUX,MAIN,AUX,MAIN word order.
        access_memory(24'h000400, 0, 8'h11);
        access_memory(24'h000401, 0, 8'h33);
        ramwr = 1;
        access_memory(24'h000400, 0, 8'h22);
        access_memory(24'h000401, 0, 8'h44);
        verify_video = 1;
        access_memory(24'h000400, 1, 8'h11);
        ramrd = 1;
        access_memory(24'h000400, 1, 8'h22);
        tkworks = 1;
        access_memory(24'h000400, 0, 8'h75);
        access_memory(24'h020400, 1, 8'h75);
        access_memory(24'h010400, 1, 8'h22);
        tkworks = 127;
        access_memory(24'h000400, 0, 8'h8a);
        access_memory(24'h800400, 1, 8'h8a);
        // Load firmware through native long addresses, then fetch legacy aliases.
        access_memory(24'hffd123, 0, 8'h5a);
        access_memory(24'he360ab, 0, 8'h6b);
        access_memory(24'he36abc, 0, 8'h7c);
        access_memory(24'hffc923, 0, 8'h9d);
        access_memory(24'h00d123, 1, 8'h5a);
        access_memory(24'h00c923, 1, 8'h9d); // unclaimed -> internal ROM
        access_memory(24'h00c6ab, 1, 8'h6b);
        access_memory(24'h00cabc, 1, 8'h7c);
        // Both LC banks retain data independently; E000 is shared between them.
        lc_write = 1;
        access_memory(24'h00d123, 0, 8'hb2);
        lc_bank2 = 0;
        access_memory(24'h00d123, 0, 8'hb1);
        access_memory(24'h00e123, 0, 8'hee);
        lc_read = 1;
        access_memory(24'h00d123, 1, 8'hb1);
        lc_bank2 = 1;
        access_memory(24'h00d123, 1, 8'hb2);
        access_memory(24'h00e123, 1, 8'hee);
        altzp = 1;
        access_memory(24'h00d123, 0, 8'ha2);
        access_memory(24'h00d123, 1, 8'ha2);
        access_memory(24'h80d123, 1, 8'ha2);
        lc_read = 0;
        access_memory(24'h00d123, 1, 8'h5a);
        if (overrun) $fatal(1, "phase overrun");
        $display("PASS MMU/SDRAM integration %0d Hz: %0d CPU transactions, firmware load/aliases, LC banks, extended AUX and packed VGA word", CLOCK_HZ, transactions);
        $finish;
    end
    initial begin
        #3000000;
        $fatal(1, "MMU/SDRAM integration timed out");
    end
endmodule
