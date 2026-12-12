`timescale 1ns/1ps
module pram_case #(
    parameter integer DATA_WIDTH = 8,
    parameter integer DEPTH = 256,
    parameter integer ADDR_WIDTH = (DEPTH > 1) ? $clog2(DEPTH) : 1
) (
    output reg done = 0
);
    reg clock = 0;
    reg [DATA_WIDTH-1:0] data = 0;
    reg [ADDR_WIDTH-1:0] rdaddress = 0;
    reg rden = 0;
    reg [ADDR_WIDTH-1:0] wraddress = 0;
    reg wren = 0;
    wire [DATA_WIDTH-1:0] q;
    wire [DATA_WIDTH-1:0] reference_q;
    reg [DATA_WIDTH-1:0] reference_words [0:DEPTH-1];
    reg [DATA_WIDTH-1:0] expected_data = 0;
    reg output_known = 0;
    integer checked_cycles = 0;

    always #5 clock = ~clock;

    pram #(
        .DATA_WIDTH(DATA_WIDTH), .DEPTH(DEPTH), .ADDR_WIDTH(ADDR_WIDTH)
    ) dut (
        clock, data, rdaddress, rden, wraddress, wren, q
    );

    pram_reference #(
        .DATA_WIDTH(DATA_WIDTH), .DEPTH(DEPTH), .ADDR_WIDTH(ADDR_WIDTH)
    ) reference_memory (
        clock, data, rdaddress, rden, wraddress, wren, reference_q
    );

    always @(posedge clock) begin : check_cycle
        if (rden) begin
            expected_data = reference_words[int'(rdaddress)];
            output_known = 1;
        end
        if (wren)
            reference_words[int'(wraddress)] = data;
        #1;
        if (output_known && (q !== expected_data || q !== reference_q))
            $fatal(1, "PRAM %0dx%0d cycle=%0d: q=%h expected=%h reference=%h",
                   DEPTH, DATA_WIDTH, checked_cycles, q, expected_data, reference_q);
        checked_cycles++;
    end

    function automatic logic [DATA_WIDTH-1:0] pattern(input integer address);
        for (int bit_index = 0; bit_index < DATA_WIDTH; bit_index++)
            pattern[bit_index] = ((address * 13 + bit_index * 7 + bit_index / 3) % 11) < 5;
    endfunction

    task automatic access(
        input bit read_enable,
        input bit write_enable,
        input integer read_address,
        input integer write_address,
        input logic [DATA_WIDTH-1:0] write_data
    );
        logic [DATA_WIDTH-1:0] held_data;
        @(negedge clock);
        held_data = q;
        rden = read_enable;
        wren = write_enable;
        rdaddress = ADDR_WIDTH'(read_address);
        wraddress = ADDR_WIDTH'(write_address);
        data = write_data;
        #1;
        if (q !== held_data)
            $fatal(1, "PRAM output changed between rising clock edges");
        @(posedge clock);
        #2;
    endtask

    initial begin
        repeat (2) @(negedge clock);

        for (int word_index = 0; word_index < DEPTH; word_index++)
            access(0, 1, 0, word_index, pattern(word_index));
        for (int word_index = 0; word_index < DEPTH; word_index++)
            access(1, 0, word_index, 0, '0);

        access(1, 1, 0, 0, ~reference_words[0]);
        access(1, 0, 0, 0, '0);
        access(1, 0, 0, 0, ~reference_words[0]);
        access(0, 1, DEPTH-1, 0, ~reference_words[0]);
        access(1, 0, 0, 0, '0);
        if (DEPTH > 1) begin
            access(1, 1, 0, DEPTH-1, ~reference_words[DEPTH-1]);
            access(1, 0, DEPTH-1, 0, '0);
        end

        access(0, 0, DEPTH-1, 0, ~reference_words[0]);
        repeat (4) @(negedge clock);
        for (int word_index = 0; word_index < DEPTH; word_index++)
            access(1, 0, word_index, 0, '0);

        for (int access_index = 0; access_index < 500; access_index++)
            access(1'($urandom), 1'($urandom),
                   int'($urandom_range(0, DEPTH-1)),
                   int'($urandom_range(0, DEPTH-1)),
                   pattern(int'($urandom_range(0, 65535))));
        for (int word_index = 0; word_index < DEPTH; word_index++)
            access(1, 0, word_index, 0, '0);

        @(negedge clock);
        rden = 0;
        wren = 0;
        done = 1;
        $display("PASS PRAM reference equivalence depth=%0d width=%0d address_bits=%0d cycles=%0d",
                 DEPTH, DATA_WIDTH, ADDR_WIDTH, checked_cycles);
    end
endmodule

module pram_reference #(
    parameter integer DATA_WIDTH = 8,
    parameter integer DEPTH = 256,
    parameter integer ADDR_WIDTH = (DEPTH > 1) ? $clog2(DEPTH) : 1
) (
    input wire clock,
    input wire [DATA_WIDTH-1:0] data,
    input wire [ADDR_WIDTH-1:0] rdaddress,
    input wire rden,
    input wire [ADDR_WIDTH-1:0] wraddress,
    input wire wren,
    output reg [DATA_WIDTH-1:0] q
);
    reg [DATA_WIDTH-1:0] mem [0:DEPTH-1];

    always @(posedge clock) begin
        if (wren) begin
            mem[wraddress] <= data;
        end
    end

    always @(posedge clock) begin
        if (rden) begin
            q <= mem[rdaddress];
        end
    end
endmodule

module pram_tb;
    wire [6:0] done;
    pram_case scb (.done(done[0]));
    pram_case #(.DATA_WIDTH(46), .DEPTH(64)) cache_words (.done(done[1]));
    pram_case #(.DATA_WIDTH(32), .DEPTH(37)) video_words (.done(done[2]));
    pram_case #(.DATA_WIDTH(1), .DEPTH(13)) single_bits (.done(done[3]));
    pram_case #(.DATA_WIDTH(24), .DEPTH(1)) single_word (.done(done[4]));
    pram_case #(.DATA_WIDTH(56), .DEPTH(16)) pixel_words (.done(done[5]));
    pram_case #(.DATA_WIDTH(16), .DEPTH(5), .ADDR_WIDTH(3))
        explicit_address (.done(done[6]));

    initial begin
        wait (&done);
        $display("PASS all PRAM configurations");
        $finish;
    end
    initial begin
        #100000;
        $fatal(1, "PRAM test timed out");
    end
endmodule
