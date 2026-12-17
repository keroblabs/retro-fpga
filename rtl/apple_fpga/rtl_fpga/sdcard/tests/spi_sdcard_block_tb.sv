`timescale 1ns/1ps
module spi_sdcard_block_tb #(
    parameter integer CLOCK_HZ = 2_400_000
);
    reg clk = 0;
    always #5 clk = ~clk;
    reg reset_n = 0;
    reg C0XX_N = 0;
    reg cpu_phi = 0;
    localparam [23:0] SD_BASE = 24'h00C0F4;
    reg [23:0] cpu_addr = SD_BASE;
    reg cpu_rw = 1;
    reg [7:0] cpu_wdata = 0;
    wire [7:0] cpu_rdata;
    wire spi_bus_cs;
    reg sd_card_detect_n = 0;
    wire m_spi_miso, m_spi_mosi, m_spi_sclk, m_spi_cs;
    bit legacy = 0;
    bit high_capacity = 1;
    integer fault = 0;
    integer r1_delay = 2;
    integer token_delay = 3;
    wire [5:0] last_opcode;
    wire [31:0] last_argument;
    wire integer commands_seen;
    integer free_edges = 0;
    integer checks = 0;

    spi_sdcard_block #(
        .CLOCK_HZ(CLOCK_HZ), .POWERUP_CYCLES(16),
        .READ_TIMEOUT_CYCLES(1200), .BUSY_TIMEOUT_CYCLES(1600)
    ) dut (.*);
    sd_spi_card_model card (
        .reset_n(reset_n), .cs(m_spi_cs), .sclk(m_spi_sclk),
        .mosi(m_spi_mosi), .miso(m_spi_miso), .legacy(legacy),
        .high_capacity(high_capacity), .fault(fault),
        .r1_delay(r1_delay), .token_delay(token_delay),
        .commands_seen(commands_seen), .last_opcode(last_opcode),
        .last_argument(last_argument)
    );

    always @(posedge m_spi_sclk or negedge m_spi_cs or negedge reset_n) begin
        if (!reset_n || !m_spi_cs) free_edges = 0;
        else begin
            free_edges++;
            if (!m_spi_mosi) $fatal(1, "MOSI low during free clocks");
        end
    end
    always @(m_spi_cs) if (reset_n && m_spi_sclk)
        $fatal(1, "CS changed with SCK high");

    task automatic write_reg(input [3:0] offset, input [7:0] value);
        @(negedge clk);
        cpu_addr = SD_BASE + {20'd0, offset};
        cpu_rw = 0; cpu_wdata = value;
        repeat (2) @(negedge clk);
        if (spi_bus_cs !== 1'b0) $fatal(1, "write must not select SPI read bus");
        cpu_phi = 1;
        @(negedge clk); cpu_phi = 0; cpu_rw = 1;
    endtask

    task automatic read_reg(input [3:0] offset, output reg [7:0] value);
        @(negedge clk);
        cpu_addr = SD_BASE + {20'd0, offset}; cpu_rw = 1;
        // PRAM is synchronous. Present the address before the completion pulse.
        repeat (2) @(negedge clk);
        if (spi_bus_cs !== !C0XX_N) $fatal(1, "SPI read bus select before cpu_phi");
        cpu_phi = 1;
        @(posedge clk);
        if (spi_bus_cs !== !C0XX_N) $fatal(1, "SPI read bus select during cpu_phi");
        value = cpu_rdata;
        @(negedge clk); cpu_phi = 0;
    endtask

    task automatic check_bus_select(input [23:0] address, input bit io_n,
                                    input bit read_cycle, input bit expected);
        @(negedge clk);
        cpu_addr = address; C0XX_N = io_n; cpu_rw = read_cycle; cpu_phi = 0;
        #1;
        if (spi_bus_cs !== expected)
            $fatal(1, "SPI bus select addr=%h C0XX_N=%b rw=%b phi=0", address, io_n, read_cycle);
        cpu_phi = 1;
        #1;
        if (spi_bus_cs !== expected)
            $fatal(1, "SPI bus select addr=%h C0XX_N=%b rw=%b phi=1", address, io_n, read_cycle);
        // End the pulse before a clock edge: this checks combinational ownership
        // without performing a register access or advancing the buffer pointer.
        cpu_phi = 0;
        if (!expected && read_cycle && cpu_rdata !== 8'hFF)
            $fatal(1, "unselected SPI read data");
        checks++;
    endtask

    task automatic expect_reg(input [3:0] offset, input [7:0] expected);
        reg [7:0] value;
        read_reg(offset, value);
        if (value !== expected)
            $fatal(1, "register %h got %h expected %h", SD_BASE + {20'd0, offset}, value, expected);
        checks++;
    endtask

    task automatic wait_idle;
        reg [7:0] status;
        for (int count = 0; count < 20000; count++) begin
            read_reg(0, status);
            if (!status[6]) begin
                if (!m_spi_cs || m_spi_sclk) $fatal(1, "idle SPI pins");
                return;
            end
        end
        $fatal(1, "controller stuck busy");
    endtask

    task automatic load_command(input [7:0] op, input [31:0] argument);
        write_reg(0, 8'h80);
        write_reg(1, op);
        write_reg(1, argument[31:24]); write_reg(1, argument[23:16]);
        write_reg(1, argument[15:8]); write_reg(1, argument[7:0]);
    endtask

    task automatic issue(input [7:0] op, input [31:0] argument);
        reg [7:0] status;
        load_command(op, argument);
        write_reg(0, 8'h40);
        read_reg(0, status);
        if (!status[6] || status[7] || status[5]) $fatal(1, "control strobes/busy readback");
    endtask

    task automatic result(input [7:0] r1, input [7:0] error_code, input integer length);
        wait_idle();
        if (free_edges != 8) $fatal(1, "missing eight trailing clocks: %0d", free_edges);
        expect_reg(1, r1); expect_reg(3, error_code);
        expect_reg(6, 8'(length)); expect_reg(7, 8'(length >> 8));
    endtask

    task automatic run_command(input [7:0] op, input [31:0] argument,
                               input [7:0] r1, input [7:0] error_code,
                               input integer length);
        integer before_count;
        before_count = commands_seen;
        issue(op, argument);
        result(r1, error_code, length);
        if (commands_seen != before_count + 1 || last_opcode !== op[5:0] || last_argument !== argument)
            $fatal(1, "wrong command framing/count CMD%0d argument %h", op, argument);
    endtask

    task automatic initialize_card(input bit is_legacy, input bit is_high_capacity);
        legacy = is_legacy; high_capacity = is_high_capacity;
        // A later reinitialization must also return to the startup clock rate.
        write_reg(4, 8'((CLOCK_HZ + 799999) / 800000 - 1)); write_reg(5, 0);
        run_command(0, 0, 1, 0, 0);
        run_command(8, 32'h1AA, is_legacy ? 8'h05 : 8'h01, is_legacy ? 8'd9 : 8'd0,
                    is_legacy ? 0 : 4);
        if (!is_legacy) begin
            write_reg(0, 8'h20);
            expect_reg(2, 0); expect_reg(2, 0); expect_reg(2, 1); expect_reg(2, 8'hAA);
        end
        for (int count = 0; count < 3; count++) begin
            run_command(55, 0, 1, 0, 0);
            run_command(41, is_legacy ? 0 : 32'h40000000, count == 2 ? 8'h00 : 8'h01, 0, 0);
        end
        run_command(58, 0, 0, 0, 4);
        write_reg(0, 8'h20);
        expect_reg(2, is_high_capacity ? 8'hC0 : 8'h80);
        expect_reg(2, 8'hFF); expect_reg(2, 8'h80); expect_reg(2, 0);
        if (!is_high_capacity) run_command(16, 512, 0, 0, 0);
    endtask

    function automatic [7:0] pattern(input integer index);
        return 8'((index * 37) ^ (index >> 8) ^ 8'hFE);
    endfunction

    task automatic fill_buffer;
        write_reg(0, 8'h20);
        for (int index = 0; index < 512; index++) write_reg(2, pattern(index));
    endtask

    task automatic check_buffer;
        write_reg(0, 8'h20);
        for (int index = 0; index < 512; index++) expect_reg(2, pattern(index));
        // Read 513 wraps to offset zero.
        expect_reg(2, pattern(0));
    endtask

    initial begin : test_sequence
        reg [7:0] value;
        integer before_count;
        repeat (3) @(negedge clk);
        reset_n = 1;
        read_reg(0, value);
        if (!value[6]) $fatal(1, "startup must be busy");
        wait_idle();
        if (free_edges != 80) $fatal(1, "startup clock count %0d", free_edges);
        expect_reg(0, 8'h10);
        expect_reg(4, 8'((CLOCK_HZ + 799999) / 800000 - 1)); expect_reg(5, 0);
        sd_card_detect_n = 1; repeat (3) @(negedge clk); expect_reg(0, 0);
        sd_card_detect_n = 0; repeat (3) @(negedge clk); expect_reg(0, 8'h10);

        // Full decode, C0XX qualifier, and cpu_phi gating.
        C0XX_N = 1;
        write_reg(4, 8'hAB); expect_reg(0, 8'hFF);
        C0XX_N = 0;
        cpu_addr = 24'h01C0F8; cpu_rw = 0; cpu_wdata = 8'hAB; cpu_phi = 1;
        @(negedge clk); cpu_phi = 0;
        cpu_addr = 24'h00C0E8; cpu_phi = 1;
        @(negedge clk); cpu_phi = 0; cpu_rw = 1;
        expect_reg(4, 8'((CLOCK_HZ + 799999) / 800000 - 1));
        cpu_addr = SD_BASE + 24'd4; cpu_rw = 0; cpu_wdata = 8'hAB;
        repeat (5) @(negedge clk); cpu_rw = 1;
        expect_reg(4, 8'((CLOCK_HZ + 799999) / 800000 - 1));

        // Only F4..FC own the read bus. Test both edges of the range,
        // the three IOMEM registers, reserved bytes, and bank qualification.
        for (int offset = 0; offset < 16; offset++) begin
            check_bus_select(24'h00C0F0 + 24'(offset), 0, 1, offset >= 4 && offset <= 12);
            check_bus_select(24'h00C0F0 + 24'(offset), 0, 0, 0);
            check_bus_select(24'h00C0F0 + 24'(offset), 1, 1, 0);
            check_bus_select(24'h01C0F0 + 24'(offset), 0, 1, 0);
            check_bus_select(24'h00C0E0 + 24'(offset), 0, 1, 0);
            check_bus_select(24'h00C100 + 24'(offset), 0, 1, 0);
        end

        initialize_card(0, 1);
        r1_delay = 8; run_command(58, 0, 0, 0, 4); r1_delay = 2;
        write_reg(4, 1); write_reg(5, 0); expect_reg(4, 1);

        // Restart loading during an active transfer, then execute the new packet.
        issue(8, 32'h1AA);
        load_command(63, 32'h12345678);
        result(1, 0, 4);
        write_reg(0, 8'h40); result(8'h04, 9, 0);
        if (last_opcode != 63 || last_argument != 32'h12345678) $fatal(1, "command snapshot/reload");

        fill_buffer();
        // 512 writes wrap too; reads and writes share the same offset.
        write_reg(2, pattern(0));
        expect_reg(2, pattern(1));
        check_buffer();
        before_count = commands_seen;
        issue(24, 5);
        // Buffer and divider accesses while busy must not corrupt the transfer.
        write_reg(0, 8'h60);
        write_reg(2, 8'h99); expect_reg(2, 8'hFF);
        write_reg(4, 8'h77); write_reg(5, 8'h66);
        result(0, 0, 512); expect_reg(4, 1); expect_reg(5, 0); expect_reg(8, 8'hE5);
        if (commands_seen != before_count + 1) $fatal(1, "start while busy was not ignored");
        expect_reg(2, pattern(0)); // Busy accesses did not advance the pointer.
        for (int index = 0; index < 512; index++)
            if (card.storage[index] !== pattern(index)) $fatal(1, "written sector byte %0d", index);
        run_command(13, 0, 0, 0, 1);
        write_reg(0, 8'h20); expect_reg(2, 0);
        run_command(17, 5, 0, 0, 512); check_buffer();
        token_delay = 0; run_command(17, 5, 0, 0, 512); check_buffer(); token_delay = 3;
        run_command(58, 0, 0, 0, 4);
        write_reg(0, 8'h20);
        repeat (4) read_reg(2, value);
        expect_reg(2, pattern(4)); // Short responses retain the rest of the RAM.
        run_command(9, 0, 0, 0, 16);
        write_reg(0, 8'h20);
        for (int index = 0; index < 16; index++) expect_reg(2, pattern(index));
        run_command(10, 0, 0, 0, 16);
        run_command(38, 0, 0, 0, 0);

        // Error completion, stale-data length, and recovery on the next command.
        fault = 1; run_command(58, 0, 8'hFF, 2, 0);
        fault = 2; run_command(17, 5, 0, 3, 0);
        fault = 4; run_command(17, 5, 0, 4, 0); expect_reg(8, 8'h08);
        fault = 3; run_command(17, 5, 0, 5, 512);
        fault = 8; run_command(17, 5, 8'h20, 9, 0);
        fault = 9; before_count = commands_seen;
        issue(17, 5); result(8'hFF, 1, 0);
        if (commands_seen != before_count) $fatal(1, "command sent to busy card");
        fault = 0; fill_buffer();
        fault = 5; run_command(24, 5, 0, 6, 512);
        fault = 6; run_command(24, 5, 0, 7, 512);
        fault = 7; run_command(24, 5, 0, 8, 512);
        fault = 11; run_command(24, 5, 0, 7, 512);
        fault = 12; run_command(24, 5, 0, 7, 512);
        fault = 13; run_command(24, 5, 0, 0, 512);
        fault = 10; run_command(13, 0, 0, 0, 1);
        write_reg(0, 8'h20); expect_reg(2, 8'h04);
        fault = 0; run_command(17, 5, 0, 0, 512); check_buffer();

        // Exercise both divider bytes, then the fastest RAM/SPI prefetch path.
        write_reg(4, 2); write_reg(5, 1); expect_reg(4, 2); expect_reg(5, 1);
        run_command(59, 1, 0, 0, 0);
        write_reg(4, 0); write_reg(5, 0);
        fill_buffer();
        run_command(24, 5, 0, 0, 512);
        run_command(17, 5, 0, 0, 512); check_buffer();
        write_reg(0, 8'h20);
        @(negedge clk); cpu_addr = SD_BASE + 24'd2; cpu_rw = 1;
        repeat (2) @(negedge clk);
        for (int index = 0; index < 8; index++) begin
            cpu_phi = 1;
            @(posedge clk);
            if (cpu_rdata !== pattern(index)) $fatal(1, "two-clock CPU buffer read spacing");
            @(negedge clk); cpu_phi = 0;
            @(negedge clk);
        end
        write_reg(4, 1);

        // Version-2 SDSC and legacy SDSC paths, with byte-addressed I/O.
        initialize_card(0, 0);
        run_command(17, 32'h00000A00, 0, 0, 512); check_buffer();
        initialize_card(1, 0);
        run_command(24, 32'h00000A00, 0, 0, 512);

        issue(17, 32'h00000A00);
        repeat (8) @(posedge m_spi_sclk);
        @(negedge clk); reset_n = 0; #1;
        if (!m_spi_cs || m_spi_sclk || !m_spi_mosi) $fatal(1, "reset pin levels");
        repeat (3) @(negedge clk); reset_n = 1;
        wait_idle();
        if (free_edges != 80) $fatal(1, "restart startup clocks");
        expect_reg(1, 8'hFF); expect_reg(3, 0);
        $display("PASS slot-7 bus, initialization SDHC/v2-SDSC/legacy, responses, sectors, CRC/errors/timeouts/reset: %0d checks at CLOCK_HZ=%0d", checks, CLOCK_HZ);
        $finish;
    end
    initial begin
        #30000000;
        $fatal(1, "SD-card integration test timed out");
    end
endmodule
