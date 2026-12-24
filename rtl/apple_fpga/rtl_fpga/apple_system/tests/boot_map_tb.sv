`timescale 1ns/1ps
module boot_map_tb;
    parameter integer CLOCK_HZ=100_700_000;
    reg clk=0;
    always #5 clk=~clk;
    reg reset_n=0, cpu_ready=0, cpu_rise_ce=0, cpu_fall_ce=0;
    reg [15:0] core_addr=0;
    reg core_rw=1, core_m1=0, core_valid=1;
    reg [7:0] core_wdata=0;
    wire [7:0] core_rdata;
    wire core_rdata_valid,core_done;
    reg core_halted=0;
    wire [9:0] debug_cpu_state=10'h100;
    wire core_halt_request, core_reset_n, core_irq_n;
    wire [23:0] cpu_addr;
    wire cpu_sdram_n,cpu_rw,cpu_m1;
    wire [7:0] cpu_wdata;
    reg [7:0] cpu_rdata=0;
    reg cpu_rdata_valid=0,cpu_done=0;
    wire SW_TEXT,SW_MIXED,SW_PAGE2,SW_HIRES,SW_ALTCHAR,SW_80COL;
    wire dhires_enable,color_enable,spi_miso,CAS_OUT,SPK_OUT,AN0,AN1,AN2,AN3;
    reg v_blanking=0,spi_cs=1,spi_clk=0,spi_mosi=0,CAS_IN=0;
    wire sd_card_detect_n=1'b1, sd_spi_miso=1'b1;
    wire sd_spi_mosi,sd_spi_sclk,sd_spi_cs_n;
    reg [7:0] boot_image [0:287];
    apple_system #(.CLOCK_HZ(CLOCK_HZ)) dut (.*);

    // Standalone public-interface test. SDRAM response is a fixed dummy
    // byte; this test certifies selection/address/ownership, not SDRAM.
    task automatic access_cpu(input [15:0] addr,input bit rd,input [7:0] data,
                              input bit mem,input [23:0] translated,
                              input [7:0] expected,input bit overlay=0);
        @(negedge clk);
        core_addr=addr; core_rw=rd; core_wdata=data;
        core_m1=rd;
        #1;
        if (cpu_sdram_n==mem || (mem && cpu_addr!=translated))
            $fatal(1,"mapping: %h rw=%b expected mem=%b %h got mem=%b %h",
                   addr,rd,mem,translated,!cpu_sdram_n,cpu_addr);
        if (cpu_rw!=rd || cpu_m1!=rd || cpu_wdata!=data)
            $fatal(1,"CPU forwarding mismatch");
        cpu_rise_ce=1;
        @(negedge clk);
        cpu_rise_ce=0;
        if (overlay) begin
            if (core_done || core_rdata_valid)
                $fatal(1,"PROM data claimed before synchronous read");
            // A deselected bridge completion must not override the PROM.
            cpu_done=1; cpu_rdata=8'h99; cpu_rdata_valid=1;
        end else if (mem) begin
            if (core_done || core_rdata_valid)
                $fatal(1,"memory completed before response");
            cpu_done=1; cpu_rdata=expected; cpu_rdata_valid=rd;
        end else begin
            if (!core_done || core_rdata_valid!=rd ||
                (rd && core_rdata!=expected))
                $fatal(1,"local cycle completion %h",addr);
        end
        @(negedge clk);
        if (mem || overlay)
            if (!core_done || core_rdata_valid!=rd ||
                (rd && core_rdata!=expected))
                $fatal(1,"memory/overlay completion %h expected %h got %h",
                       addr,expected,core_rdata);
        cpu_done=0; cpu_rdata_valid=0;
        // Hold the bus until the end of the real CPU phase.
        repeat (3) @(negedge clk);
        if (rd && (!core_rdata_valid || core_rdata!=expected))
            $fatal(1,"read data not retained through high phase");
        cpu_fall_ce=1;
        @(negedge clk); cpu_fall_ce=0;
    endtask

    // A 65C816 internal cycle may have any address/rw on its pins.
    // Even a stale bridge acknowledgement must not become a CPU response.
    task automatic idle_cpu(input [15:0] addr,input bit rd,input [7:0] data=0);
        @(negedge clk);
        core_valid=0; core_addr=addr; core_rw=rd; core_wdata=data; core_m1=0;
        #1;
        if (!cpu_sdram_n || core_done || core_rdata_valid)
            $fatal(1,"invalid CPU cycle selected a bus %h",addr);
        cpu_rise_ce=1;
        @(negedge clk); cpu_rise_ce=0;
        cpu_done=1; cpu_rdata_valid=1; cpu_rdata=8'h99;
        repeat (3) begin
            @(negedge clk);
            if (core_done || core_rdata_valid || !cpu_sdram_n)
                $fatal(1,"invalid CPU cycle received a response %h",addr);
        end
        cpu_done=0; cpu_rdata_valid=0;
        cpu_fall_ce=1;
        @(negedge clk); cpu_fall_ce=0; core_valid=1;
    endtask

    task automatic sw(input [15:0] addr,input [7:0] data=0);
        access_cpu(addr,0,data,0,0,0);
    endtask
    task automatic reset_system;
        @(negedge clk); reset_n=0; cpu_ready=0;
        repeat (5) @(negedge clk);
        reset_n=1;
        repeat (5) @(negedge clk);
        cpu_ready=1;
    endtask

    // Deliver a real 13-bit SPI command plus legacy preamble/trailer.
    // Bus phases are advanced separately to prove reset waits for a fall.
    task automatic spi_bit(input bit value);
        spi_mosi=value;
        repeat (6) @(negedge clk);
        spi_clk=1;
        repeat (6) @(negedge clk);
        spi_clk=0;
        repeat (6) @(negedge clk);
    endtask

    task automatic spi_write(input [4:0] sel,input [7:0] data);
        reg [12:0] word_data;
        word_data={sel,data};
        repeat (5) spi_bit(0);
        spi_cs=0;
        repeat (6) @(negedge clk);
        for (int i=12;i>=0;i--) spi_bit(word_data[i]);
        spi_bit(0);
        spi_cs=1;
        repeat (6) @(negedge clk);
    endtask

    task automatic physical_cycle;
        cpu_rise_ce=1;
        @(negedge clk); cpu_rise_ce=0;
        repeat (5) @(negedge clk);
        cpu_fall_ce=1;
        @(negedge clk); cpu_fall_ce=0;
        repeat (5) @(negedge clk);
    endtask

    initial begin
        $readmemh("boot_rom.hex", boot_image);
        reset_system();
        idle_cpu(16'hc046,0);
        idle_cpu(16'hc030,1);
        idle_cpu(16'hc073,0,8'h0f);
        idle_cpu(16'hc005,0);
        idle_cpu(16'h0200,0,8'h55);
        idle_cpu(16'hfffc,1);
        if (SPK_OUT || CAS_OUT) $fatal(1,"invalid cycle toggled IO");
        access_cpu(16'h0200,1,0,1,24'h000200,8'h42);
        access_cpu(16'hfedf,1,0,1,24'h10fedf,8'h42);
        for (int i=0;i<288;i++)
            access_cpu(16'hfee0+16'(i),1,0,0,0,boot_image[i],1);
        access_cpu(16'hfffc,1,0,0,0,8'he0,1);
        access_cpu(16'hfffd,1,0,0,0,8'hfe,1);
        // MAIN and every AUX bank, including bank 15 while boot is active.
        access_cpu(16'h0800,0,8'h11,1,24'h000800,0);
        sw(16'hc003); sw(16'hc005); sw(16'hc009);
        for (int bank=0;bank<16;bank++) begin
            sw(16'hc073,8'hf0 | 8'(bank));
            access_cpu(16'h0200,0,8'ha5,1,(24'(bank+1)<<16)|24'h000200,0);
            access_cpu(16'h0000,1,0,1,24'(bank+1)<<16,8'h42);
        end
        // Language-card RAM writes can load the two ROM D-page halves.
        access_cpu(16'hc081,1,0,0,0,0);
        access_cpu(16'hc081,1,0,0,0,0);
        access_cpu(16'hd000,0,8'h5a,1,24'h10d000,0);
        access_cpu(16'hc089,1,0,0,0,0);
        access_cpu(16'hc089,1,0,0,0,0);
        access_cpu(16'hd000,0,8'h5b,1,24'h10c000,0);
        access_cpu(16'hfee0,0,8'h5c,1,24'h10fee0,0);
        // Leave C073 at 15 intentionally to prove immediate protection.
        access_cpu(16'hc046,1,0,0,0,0);
        access_cpu(16'hfee0,1,0,0,0,boot_image[0],1);
        sw(16'hc046);
        access_cpu(16'h0200,0,8'hbb,1,24'h010200,0);
        access_cpu(16'h0000,1,0,1,24'h010000,8'h12);
        access_cpu(16'hd000,0,8'hbb,1,24'h01c000,0);
        sw(16'hc073,8'h0f);
        access_cpu(16'h0200,0,8'hcc,1,24'h010200,0);
        sw(16'hc073,8'h06);
        access_cpu(16'h0200,0,8'hcc,1,24'h070200,0);
        // Normal ROM reads remain available; writes with LC disabled do not.
        access_cpu(16'hc082,1,0,0,0,0);
        access_cpu(16'hfee0,1,0,1,24'h10fee0,8'h5c);
        access_cpu(16'hfffc,1,0,1,24'h10fffc,8'h34);
        access_cpu(16'hfffd,1,0,1,24'h10fffd,8'h12);
        access_cpu(16'hd000,0,8'h00,0,0,0);
        access_cpu(16'hc600,1,0,1,24'h106000,8'h01);
        access_cpu(16'hc800,1,0,1,24'h106800,8'h02);
        access_cpu(16'hcfff,1,0,1,24'h106fff,8'h03);
        access_cpu(16'hc800,1,0,0,0,0);
        access_cpu(16'hc300,1,0,1,24'h10c300,8'h04);
        // Exercise the real SPI -> CPU-visible keyboard/status path.
        core_valid=0;
        spi_write(5'd18,8'h01); // AKD is published independently.
        spi_write(5'd2,8'h0b);  // Up arrow
        physical_cycle();
        core_valid=1;
        access_cpu(16'hc000,1,0,0,0,8'h8b);
        access_cpu(16'hc00f,1,0,0,0,8'h8b);
        sw(16'hc003); sw(16'hc051);
        access_cpu(16'hc013,1,0,0,0,8'h8b);
        access_cpu(16'hc01a,1,0,0,0,8'h8b);
        access_cpu(16'hc000,1,0,0,0,8'h8b);
        idle_cpu(16'hc010,1); // Invalid cycle cannot clear the strobe.
        access_cpu(16'hc000,1,0,0,0,8'h8b);
        access_cpu(16'hc010,1,0,0,0,8'h8b); // Read clears only strobe.
        access_cpu(16'hc000,1,0,0,0,8'h0b);
        access_cpu(16'hc010,1,0,0,0,8'h8b);
        core_valid=0;
        spi_write(5'd2,8'h0a);  // Down arrow
        physical_cycle();
        spi_write(5'd18,8'h00); // Release while strobe is still pending.
        physical_cycle();
        core_valid=1;
        access_cpu(16'hc000,1,0,0,0,8'h8a);
        access_cpu(16'hc010,1,0,0,0,8'h0a);
        access_cpu(16'hc000,1,0,0,0,8'h0a);
        access_cpu(16'hc013,1,0,0,0,8'h8a);
        sw(16'hc002); sw(16'hc050);
        access_cpu(16'hc013,1,0,0,0,8'h0a);
        access_cpu(16'hc01a,1,0,0,0,8'h0a);
        core_valid=0;
        spi_write(5'd2,8'h41);
        physical_cycle();
        core_valid=1;
        sw(16'hc01f,8'hff); // Any C01x write clears strobe.
        access_cpu(16'hc000,1,0,0,0,8'h41);
        access_cpu(16'hc010,1,0,0,0,8'h41);
        // Select LC RAM, AUX, and a live button before the local reset.
        sw(16'hc009); sw(16'hc005);
        access_cpu(16'hc080,1,0,0,0,0);
        core_valid=0;
        spi_write(5'd8,8'h01);
        spi_write(5'd18,8'h01);
        spi_write(5'd2,8'h41);
        physical_cycle();
        spi_write(5'd17,8'h00);
        physical_cycle();
        if (!core_reset_n) $fatal(1,"invalid reset payload accepted");
        spi_write(5'd17,8'h01);
        if (!core_reset_n) $fatal(1,"CPU reset asserted away from falling edge");
        physical_cycle();
        if (core_reset_n) $fatal(1,"CPU reset did not assert");
        repeat (15) begin
            physical_cycle();
            if (core_reset_n) $fatal(1,"CPU reset released too soon");
        end
        physical_cycle();
        if (!core_reset_n) $fatal(1,"CPU reset did not release");
        core_valid=1;
        // Local reset must not reload the overlay, lose the ROM map or SW0.
        access_cpu(16'hfffc,1,0,1,24'h10fffc,8'h34);
        access_cpu(16'h0200,1,0,1,24'h000200,8'h42);
        access_cpu(16'hc061,1,0,0,0,8'h80);
        access_cpu(16'hc000,1,0,0,0,8'h00);
        access_cpu(16'hc010,1,0,0,0,8'h80); // Physical level survives CPU reset.
        reset_system();
        access_cpu(16'hc010,1,0,0,0,8'h00);
        access_cpu(16'hfee0,1,0,0,0,boot_image[0],1);
        sw(16'hc005); sw(16'hc073,8'h0f);
        access_cpu(16'h0200,0,8'h01,1,24'h100200,0);
        $display("PASS FPGA bootstrap map and PROM ownership %0d Hz",CLOCK_HZ);
        $finish;
    end
endmodule
