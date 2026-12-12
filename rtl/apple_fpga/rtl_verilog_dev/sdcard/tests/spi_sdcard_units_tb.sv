`timescale 1ns/1ps
module spi_sdcard_units_tb;
    reg clk = 0;
    always #5 clk = ~clk;
    reg reset_n = 0;
    reg begin_load = 0;
    reg load_byte = 0;
    reg [7:0] data = 0;
    wire [39:0] command;
    wire [7:0] crc_byte;
    reg start = 0;
    reg [15:0] divider = 0;
    reg [7:0] tx_data = 0;
    wire [7:0] rx_data;
    wire busy, done, mosi, sclk;
    integer rising_edges = 0;
    time last_edge;
    bit checking_edges = 0;

    spi_sdcard_command loader (.*);
    spi_sdcard_byte serializer (
        .clk(clk), .reset_n(reset_n), .start(start), .divider(divider),
        .tx_data(tx_data), .rx_data(rx_data), .busy(busy), .done(done),
        .miso(mosi), .mosi(mosi), .sclk(sclk)
    );

    // Polynomial long division, independent of the RTL's byte-at-a-time LFSR.
    function automatic [7:0] reference_crc(input [39:0] message);
        reg [46:0] remainder;
        remainder = {message, 7'd0};
        for (int index = 46; index >= 7; index--)
            if (remainder[index]) remainder ^= 47'h89 << (index - 7);
        return {remainder[6:0], 1'b1};
    endfunction

    task automatic restart_load;
        @(negedge clk); begin_load = 1;
        @(negedge clk); begin_load = 0;
        if (crc_byte !== 8'h01 || command !== 0) $fatal(1, "loader reset");
    endtask

    task automatic load(input [7:0] value);
        @(negedge clk); data = value; load_byte = 1;
        @(negedge clk); load_byte = 0;
    endtask

    task automatic check_command(input [7:0] op, input [31:0] argument);
        reg [39:0] expected;
        expected = {{2'b01, op[5:0]}, argument};
        restart_load();
        load(op);
        load(argument[31:24]); load(argument[23:16]);
        load(argument[15:8]); load(argument[7:0]);
        if (command !== expected || crc_byte !== reference_crc(expected))
            $fatal(1, "command/CRC mismatch: %h %h expected %h %h",
                   command, crc_byte, expected, reference_crc(expected));
    endtask

    always @(sclk) if (checking_edges) begin
        if (last_edge != 0 && $time - last_edge != (time'(divider) + 64'd1) * 64'd10)
            $fatal(1, "SPI half-period does not match divider");
        last_edge = $time;
        if (sclk) rising_edges++;
    end

    task automatic transfer(input [7:0] value, input [15:0] div);
        @(negedge clk);
        divider = div; tx_data = value; start = 1;
        rising_edges = 0; last_edge = 0; checking_edges = 1;
        @(negedge clk); start = 0;
        // Starting again while busy must not overwrite the active byte.
        @(negedge clk); start = 1; tx_data = ~value;
        @(negedge clk); start = 0;
        wait (done); #1;
        if (rx_data !== value || busy || sclk || !mosi || rising_edges != 8)
            $fatal(1, "SPI byte mismatch tx=%h rx=%h edges=%0d", value, rx_data, rising_edges);
        checking_edges = 0;
        @(posedge clk); #1;
        if (done) $fatal(1, "done must be a one-clock pulse");
    endtask

    initial begin
        repeat (3) @(negedge clk);
        reset_n = 1;
        check_command(0, 0);
        if (crc_byte != 8'h95) $fatal(1, "CMD0 CRC");
        check_command(8, 32'h1AA);
        if (crc_byte != 8'h87) $fatal(1, "CMD8 CRC");
        for (int trial = 0; trial < 100; trial++)
            check_command(8'($urandom_range(0, 63)), $urandom);
        // No five-byte limit: a sixth byte shifts and contributes to the CRC.
        check_command(17, 32'h12345678);
        load(8'hA5);
        if (command !== 40'h12345678A5) $fatal(1, "extra load was limited");
        restart_load(); load(8'h24); load(8'hAA); restart_load();
        check_command(24, 32'h89ABCDEF);
        for (int div = 0; div <= 7; div++) begin
            transfer(8'h00, 16'(div)); transfer(8'hFF, 16'(div));
            transfer(8'h96, 16'(div)); transfer(8'h81, 16'(div));
        end
        @(negedge clk); start = 1;
        @(negedge clk); start = 0;
        repeat (3) @(negedge clk);
        reset_n = 0; #1;
        if (busy || done || sclk || !mosi) $fatal(1, "reset during SPI byte");
        $display("PASS command loader CRC7, reload, unlimited loading, and SPI mode-0 dividers 0..7");
        $finish;
    end
    initial begin
        #1000000;
        $fatal(1, "unit tests timed out");
    end
endmodule
