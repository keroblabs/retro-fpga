`timescale 1ns/1ps
// Execute actual 65C816 instructions against the pin-level SDRAM model.
module apple_soc_top_tb #(
    parameter integer CLOCK_HZ = 100_700_000,
    parameter integer CL = 2
);
    localparam real HALF_NS = 500_000_000.0 / CLOCK_HZ;
    reg clk = 0;
    reg reset_n = 0;
    reg irq_n = 1;
    reg nmi_n = 1;
    reg abort_n = 1;
    reg color_enable = 1;
    reg [3:0] mem_instance = 4'd0;
    wire cas_sig_out;
    wire speaker_out;
    reg cas_sig_in = 1;
    reg button_0_in = 0;
    reg button_1_in = 1;
    reg button_2_in = 0;
    reg paddle_0_in = 0;
    reg paddle_1_in = 1;
    reg paddle_2_in = 0;
    reg paddle_3_in = 1;
    reg sd_card_detect_n = 0;
    reg m_spi_miso = 1;
    wire m_spi_mosi;
    wire m_spi_sclk;
    wire m_spi_cs;
    reg uart_rx_pin_i = 1;
    wire uart_tx_pin_o;
    wire uart_rx_irq_o;
    wire uart_tx_irq_o;
    wire uart_rx_clock_o;
    wire uart_tx_clock_o;
    wire [3:0] vga_r;
    wire [3:0] vga_g;
    wire [3:0] vga_b;
    wire vga_hsync_n;
    wire vga_vsync_n;
    wire vga_de;
    wire vga_pixel_ce;
    wire v_blanking;
    wire video_underrun;
    wire fetch_error;
    wire [31:0] SD_data;
    wire [12:0] SD_addr;
    wire [3:0] SD_dqm;
    wire [1:0] SD_ba;
    wire SD_cs;
    wire SD_we;
    wire SD_ras;
    wire SD_cas;
    wire SD_ready;
    wire SD_clk;
    wire SD_cke;
    wire DEBUG_refresh;
    wire DEBUG_active;
    wire cpu_clk;
    wire cpu_rise_ce;
    wire cpu_fall_ce;
    wire cpu_ready;
    wire cpu_ce;
    wire cpu_core_ready;
    wire [23:0] cpu_addr;
    wire cpu_rw;
    wire cpu_m1;
    wire cpu_vpa;
    wire cpu_vda;
    wire cpu_mlb;
    wire cpu_vpb;
    wire [7:0] cpu_wdata;
    wire [7:0] cpu_rdata;
    wire [23:0] mem_addr;
    wire SDRAM_N;
    wire cpu_sdram_n;
    wire C0XX_N;
    wire BOOTLDR_N;
    wire RAM_EN_N;
    wire ROM_EN_N;
    wire IOSEL_N;
    wire IOSTB_N;
    wire spi_bus_cs;
    wire uart_bus_cs;
    wire softsw_bus_cs;
    wire phase_ready;
    wire phase_overrun;
    wire cpu_bus_error;
    wire SW_80STORE;
    wire SW_RAMRD;
    wire SW_RAMWRT;
    wire SW_INTCXROM;
    wire SW_ALTZP;
    wire SW_SLOTC3ROM;
    wire SW_INTC3ROM;
    wire [6:0] SW_BANK_SEL;
    wire SW_80COL;
    wire SW_ALTCHARSET;
    wire SW_TEXT;
    wire SW_MIXED;
    wire SW_PAGE2;
    wire SW_HIRES;
    wire SW_AN0;
    wire SW_AN1;
    wire SW_AN2;
    wire SW_DHIRES;
    wire SW_LCRAM;
    wire SW_LCBNK2;
    wire SW_LCWRT;
    wire SW_LC_PREWRITE;
    wire SW_BOOTLDR;
    always #(HALF_NS) clk = ~clk;
    apple_soc_top #(.CLOCK_HZ(CLOCK_HZ), .CAS_LATENCY(CL),
        .POWERUP_DELAY_US(200), .CACHE_INDEX_BITS(3)) dut (.*);

    wire chip_clk, chip_cke;
    wire [3:0] chip_command, chip_dqm;
    wire [12:0] chip_address;
    wire [1:0] chip_bank;
    assign #0.4 chip_clk = SD_clk;
    assign #1.6 chip_command = {SD_cs, SD_ras, SD_cas, SD_we};
    assign #1.6 chip_address = SD_addr;
    assign #1.6 chip_bank = SD_ba;
    assign #1.6 chip_dqm = SD_dqm;
    assign #1.6 chip_cke = SD_cke;
    integer refreshes, max_gap;
    sdram_device_model #(.PERIOD_NS(2.0 * HALF_NS), .CL(CL)) ram (
        .clk(chip_clk), .reset_n(reset_n), .cke(chip_cke), .command(chip_command),
        .addr(chip_address), .ba(chip_bank), .dqm(chip_dqm), .dq(SD_data),
        .fpga_drive(dut.u_memory.u_mmu.controller.oe_write),
        .runtime_refreshes(refreshes), .max_refresh_gap(max_gap)
    );

    integer pc = 0;
    integer cpu_cycles = 0, boot_reads = 0, memory_cycles = 0, io_cycles = 0;
    integer internal_cycles = 0, spi_reads = 0, uart_reads = 0, video_reads = 0;
    integer reset_vectors = 0, opcode_hits = 0, data_hits = 0;
    integer uart_rx_irqs = 0, uart_tx_irqs = 0;
    integer cassette_accesses = 0, speaker_accesses = 0, gpio_reads = 0;
    bit expected_cassette = 0, expected_speaker = 0;
    bit passed = 0;
    reg [23:0] last_opcode;
    reg [23:0] last_data_address;
    reg [7:0] last_data_value;
    // A small assembled fixture replaces only the simulated PROM contents.
    // The checked-in bootrom.hex remains the requested character-ROM copy.
    task automatic emit(input byte value);
        if (pc >= 4096) $fatal(1, "test ROM overflow");
        dut.u_bootrom.mem[pc] = value;
        pc++;
    endtask
    task automatic immediate(input byte value);
        emit('hA9); emit(value); // LDA #imm
    endtask
    task automatic absolute(input byte opcode, input bit [15:0] address);
        emit(opcode); emit(address[7:0]); emit(address[15:8]);
    endtask
    task automatic long_op(input byte opcode, input bit [23:0] address);
        absolute(opcode, address[15:0]); emit(address[23:16]);
    endtask
    task automatic store(input bit [15:0] address, input byte value);
        immediate(value); absolute('h8D, address);
    endtask
    task automatic store_long(input bit [23:0] address, input byte value);
        immediate(value); long_op('h8F, address);
    endtask
    task automatic compare(input byte expected);
        emit('hC9); emit(expected); // CMP #imm
        emit('hF0); emit(6); // BEQ over inline failure signature and STP
        store('h0301, 'hEE); emit('hDB);
    endtask
    task automatic read_check(input bit [15:0] address, input byte expected);
        absolute('hAD, address); compare(expected);
    endtask
    task automatic read_long_check(input bit [23:0] address, input byte expected);
        long_op('hAF, address); compare(expected);
    endtask
    task automatic check_uart_reset_release;
        @(posedge clk); #1;
        if (dut.uart_reset_n !== 1'b0)
            $fatal(1, "UART reset released before two master-clock edges");
        @(posedge clk); #1;
        if (dut.uart_reset_n !== 1'b1)
            $fatal(1, "UART reset failed to release after two master-clock edges");
    endtask

    initial begin
        #1;
        for (int i = 0; i < 4096; i++) dut.u_bootrom.mem[i] = 'hEA;
        dut.u_bootrom.mem['hFFC] = 0;
        dut.u_bootrom.mem['hFFD] = 'hF0;
        emit('h78); // SEI
        read_check('hC01A, 'h80); // reset text status
        read_check('hC019, 'h80); // vertical active, even in horizontal porches
        read_check('hC000, 'hFF); // unimplemented keyboard / default bus
        read_check('hC0A4, 'hFF); // UART does not own unused slot-2 offsets
        // Every cassette/speaker alias toggles on both reads and writes.
        for (int offset = 0; offset < 16; offset++) begin
            read_check(16'('hC020 + offset), 'hFF);
            store(16'('hC020 + offset), 0);
            read_check(16'('hC030 + offset), 'hFF);
            store(16'('hC030 + offset), 0);
        end
        // The bench drives A5, then 5A after the ignored C060 write.
        for (int offset = 0; offset < 16; offset++)
            read_check(16'('hC060 + offset), 8'((('hA5 >> (offset % 8)) & 1) << 7));
        store('hC060, 'hFF);
        for (int offset = 0; offset < 16; offset++)
            read_check(16'('hC060 + offset), 8'((('h5A >> (offset % 8)) & 1) << 7));
        // Matching addresses outside bank zero remain ordinary RAM.
        store_long('h01C020, 'hD6); read_long_check('h01C020, 'hD6);
        store_long('h01C030, 'h29); read_long_check('h01C030, 'h29);
        store('h0400, 'h11);
        store('hC005, 0); // AUX writes
        store('h0400, 'h22);
        store('hC004, 0);
        read_check('h0400, 'h11);
        store('hC003, 0); // AUX reads
        read_check('h0400, 'h22);
        store('hC002, 0);
        // 80STORE keeps video on page 1 while PAGE2 selects CPU AUX.
        store('hC001, 0); store('hC055, 0);
        read_check('hC018, 'h80); read_check('hC01C, 'h80);
        read_check('h0400, 'h22);
        store('hC054, 0); read_check('h0400, 'h11);
        store('hC000, 0);
        // Select extended AUX bank 3 and retain native bank-1 contents.
        store('hC073, 2);
        read_check('hC073, 2);
        store('hC005, 0);
        store('h0400, 'h33);
        store('hC004, 0);
        read_long_check('h030400, 'h33);
        read_long_check('h010400, 'h22);
        store('hC073, 0);
        // UART registered readback, enables, and exact bank/slot qualification.
        store('hC0A1, 7); store('hC0A2, 0); store('hC0A0, 'h3C);
        read_check('hC0A1, 7); read_check('hC0A2, 0); read_check('hC0A0, 'hBC);
        store_long('h01C0A1, 'h55);
        read_check('hC0A1, 7);
        store('hC0A3, 'h96); // transmit; bench also injects a received byte
        // The SPI engine owns its registers during its automatic power-up
        // clocks. Poll busy before programming the transfer divider/buffer.
        absolute('hAD, 'hC0F0); emit('h29); emit('h40); emit('hD0); emit('hF9);
        store('hC0F4, 'h34); store('hC0F5, 'h12);
        read_check('hC0F4, 'h34); read_check('hC0F5, 'h12);
        store_long('h01C0F4, 'hAA);
        read_check('hC0F4, 'h34);
        // Auto-incrementing SPI-buffer reads must deliver the pre-increment byte.
        store('hC0F0, 'h20);
        store('hC0F2, 'hA6); store('hC0F2, 'h59);
        store('hC0F0, 'h20);
        read_check('hC0F2, 'hA6); read_check('hC0F2, 'h59);
        read_check('hC0A3, 'h69); // accepted DATA read clears receive IRQ once
        read_check('hC0A0, 'hBC); // acknowledge TX IRQ
        // LC mapping also covers the ROM program itself; execute these
        // changes from ordinary RAM and restore ROM reads before returning.
        begin
            byte lc_routine[$];
            integer saved_pc;
            saved_pc = pc;
            pc = 'hC00;
            emit('hEA); emit('hEA); emit('hEA); emit('hEA); // shared instruction-cache words
            store('hD123, 'hB2);
            absolute('hAD, 'hC083); absolute('hAD, 'hC083);
            read_check('hD123, 'hB2);
            absolute('hAD, 'hC08B); absolute('hAD, 'hC08B);
            store('hD123, 'hB1); read_check('hD123, 'hB1);
            absolute('hAD, 'hC083); read_check('hD123, 'hB2);
            absolute('hAD, 'hC082); // ROM reads / RAM writes disabled
            emit('h60); // RTS
            for (int i = 'hC00; i < pc; i++) lc_routine.push_back(dut.u_bootrom.mem[i]);
            pc = saved_pc;
            for (int i = 0; i < lc_routine.size(); i++) store(16'('h0200 + i), lc_routine[i]);
            absolute('h20, 'h0200); // JSR
        end
        // Firmware backing is writable only through native bank addresses.
        store_long('hFFD123, 'h5A);
        store_long('hE37023, 'h6B);
        store_long('hE37824, 'h7C);
        store_long('hFFCFFF, 'h8D);
        read_check('hC723, 'h6B);
        read_check('hC824, 'h7C);
        // Copy a continuation into RAM, then disable the boot overlay there.
        // This verifies instruction fetches through both PROM and SDRAM caches.
        begin
            byte continuation[$];
            integer saved_pc;
            saved_pc = pc;
            pc = 'hC00;
            absolute('hAD, 'hC04E); // disable boot overlay
            read_check('hD123, 'h5A);
            store('hD123, 'hEE); // denied ROM write must not alter backing
            read_check('hD123, 'h5A);
            store('hC723, 'hEE); // denied external firmware write
            read_check('hC723, 'h6B);
            read_check('hC824, 'h7C);
            read_check('hCFFF, 'h8D); // releases expansion owner
            store('hC007, 0); // INTCXROM overrides slots
            read_check('hC723, 'hEA); // provision the matching internal byte below
            store('hC006, 0);
            absolute('hAD, 'hC04F); // re-enable overlay
            absolute('h4C, 'hFD00);
            for (int i = 'hC00; i < pc; i++) continuation.push_back(dut.u_bootrom.mem[i]);
            pc = saved_pc;
            store_long('hFFC723, 'hEA);
            for (int i = 0; i < continuation.size(); i++) store(16'('h0200 + i), continuation[i]);
            absolute('h4C, 'h0200);
        end
        if (pc >= 'hC00) $fatal(1, "test main overlaps continuation");
        pc = 'hD00;
        store('h0300, 'hA5); emit('hDB); // success and STP
        pc = 'hE00;
        store('h0301, 'hEE); emit('hDB); // failure and STP
        repeat (8) @(negedge clk);
        reset_n = 1;
        check_uart_reset_release();
        // A reset pulse entirely between master-clock edges must still
        // assert the UART reset and restart its two-edge release delay.
        @(negedge clk); #1;
        reset_n = 0;
        #1;
        if (dut.uart_reset_n !== 1'b0)
            $fatal(1, "Short asynchronous reset did not assert UART reset");
        reset_n = 1;
        check_uart_reset_release();
        $display("PASS SoC UART reset: two-edge release and between-clock reset pulse");
        wait (passed);
        // Preserve fixed CPU/video scheduling and refresh through a full frame.
        wait (!vga_vsync_n);
        wait (vga_vsync_n);
        if (reset_vectors != 2 || boot_reads < 10 || memory_cycles < 10 ||
            io_cycles < 10 || internal_cycles == 0 || spi_reads < 6 || uart_reads < 6 ||
            opcode_hits == 0 || data_hits == 0 || video_reads < 100 || refreshes < 100 ||
            uart_rx_irqs == 0 || uart_tx_irqs == 0)
            $fatal(1, "missing coverage: vectors=%0d boot=%0d memory=%0d io=%0d internal=%0d spi=%0d uart=%0d I/D hits=%0d/%0d video=%0d refresh=%0d IRQs=%0d/%0d",
                reset_vectors, boot_reads, memory_cycles, io_cycles, internal_cycles, spi_reads,
                uart_reads, opcode_hits, data_hits, video_reads, refreshes, uart_rx_irqs, uart_tx_irqs);
        if (cassette_accesses != 32 || speaker_accesses != 32 || gpio_reads != 32)
            $fatal(1, "missing GPIO coverage: cassette=%0d speaker=%0d inputs=%0d",
                cassette_accesses, speaker_accesses, gpio_reads);
        $display("PASS SoC %0d Hz CL%0d: actual P65C816 reset/ROM/RAM/AUX/LC/firmware/I-O execution, cassette/speaker toggles, mirrored GPIO inputs, UART TX/RX IRQs, SPI buffer read side effects, %0d CPU slots, %0d video reads, %0d refreshes", CLOCK_HZ, CL, cpu_cycles, video_reads, refreshes);
        $finish;
    end

    initial begin
        wait (dut.cpu_bus_accept && !cpu_rw && cpu_addr == 'h00C060);
        @(negedge clk);
        {paddle_3_in, paddle_2_in, paddle_1_in, paddle_0_in,
         button_2_in, button_1_in, button_0_in, cas_sig_in} = 8'h5A;
    end

    // Check the exported pins on every master clock, including the clocks
    // between accesses, to catch repeated toggles during a CPU half-phase.
    always @(posedge clk) begin
        if (!reset_n) begin
            expected_cassette = 0;
            expected_speaker = 0;
        end else if (dut.cpu_bus_accept && cpu_valid_pins() && !C0XX_N) begin
            if (cpu_addr[7:4] == 4'h2) begin
                expected_cassette = !expected_cassette;
                cassette_accesses++;
            end
            if (cpu_addr[7:4] == 4'h3) begin
                expected_speaker = !expected_speaker;
                speaker_accesses++;
            end
            if (cpu_rw && cpu_addr[7:4] == 4'h6) gpio_reads++;
        end
        #1;
        if (cas_sig_out !== expected_cassette || speaker_out !== expected_speaker)
            $fatal(1, "cassette/speaker pins did not toggle exactly once per qualified access");
    end

    // UART baud_div=7 gives eight master clocks per bit.
    initial begin
        wait (dut.cpu_bus_accept && !cpu_rw && cpu_addr == 'h00C0A3);
        repeat (8) @(negedge clk);
        uart_rx_pin_i = 0;
        repeat (8) @(negedge clk);
        for (int bit_index = 0; bit_index < 8; bit_index++) begin
            uart_rx_pin_i = 1'(8'h69 >> bit_index);
            repeat (8) @(negedge clk);
        end
        uart_rx_pin_i = 1;
    end

    always @(posedge clk) begin
        if (reset_n) begin
            if (cpu_bus_error || phase_overrun || fetch_error || video_underrun)
                $fatal(1, "SoC bus/video failure at CPU %06h, opcode %06h: bus=%b phase=%b fetch=%b underrun=%b",
                    cpu_addr, last_opcode, cpu_bus_error, phase_overrun, fetch_error, video_underrun);
            if (!cpu_ready && cpu_ce) $fatal(1, "CPU advanced before memory ready");
            if (cpu_ce && !dut.cycle_complete) $fatal(1, "CPU advanced before bus completion");
            if (SW_80STORE && dut.u_memory.SW_PAGE2)
                $fatal(1, "80STORE CPU banking changed the displayed page");
            if ((uart_rx_irq_o || uart_tx_irq_o) && dut.u_cpu.IRQ_N)
                $fatal(1, "UART interrupt did not reach active-low CPU IRQ");
            if (cpu_ce && cpu_rw && cpu_vda && !cpu_vpa) begin
                last_data_address = cpu_addr;
                last_data_value = cpu_rdata;
            end
            if (dut.memory_valid && cpu_sdram_n) $fatal(1, "SDRAM responded to deselected CPU");
            if (dut.u_memory.u_mmu.cache_done && dut.u_memory.u_mmu.cache_hit) begin
                if (dut.u_memory.u_mmu.active_instruction) opcode_hits++;
                else data_hits++;
            end
            if (dut.u_memory.mmu_video_valid) video_reads++;
            if (uart_rx_irq_o) uart_rx_irqs++;
            if (uart_tx_irq_o) uart_tx_irqs++;
            if (dut.cpu_bus_accept) begin
                cpu_cycles++;
                if (!cpu_valid_pins()) internal_cycles++;
                if (!cpu_sdram_n) memory_cycles++;
                if (!BOOTLDR_N && cpu_valid_pins()) boot_reads++;
                if (!C0XX_N && cpu_valid_pins()) io_cycles++;
                if (spi_bus_cs) spi_reads++;
                if (uart_bus_cs) uart_reads++;
                if (spi_bus_cs && (uart_bus_cs || softsw_bus_cs) || uart_bus_cs && softsw_bus_cs)
                    $fatal(1, "overlapping peripheral read drivers");
                if (cpu_m1) last_opcode = cpu_addr;
                if (!cpu_vpb && cpu_addr[15:1] == 15'h7FFE) begin
                    reset_vectors++;
                    if (BOOTLDR_N || !cpu_sdram_n) $fatal(1, "reset vector did not select PROM");
                end
                if (cpu_valid_pins() && !cpu_rw && cpu_addr == 'h000301)
                    $fatal(1, "self-test CMP failed near opcode %06h, last data read %06h = %02h", last_opcode, last_data_address, last_data_value);
                if (cpu_valid_pins() && !cpu_rw && cpu_addr == 'h000300 && cpu_wdata == 'hA5)
                    passed = 1;
            end
        end
    end
    function automatic bit cpu_valid_pins();
        return cpu_vpa || cpu_vda;
    endfunction
    always @(posedge chip_clk) begin
        if (reset_n && cpu_ready && cpu_clk && cpu_sdram_n &&
            (chip_command == 4'b0101 || chip_command == 4'b0100))
            $fatal(1, "SDRAM READ/WRITE during deselected CPU phase");
    end
    initial begin
        #25000000;
        $fatal(1, "SoC timeout near CPU address %06h, opcode %06h", cpu_addr, last_opcode);
    end
endmodule
