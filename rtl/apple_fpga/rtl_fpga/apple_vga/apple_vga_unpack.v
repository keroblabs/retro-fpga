module apple_vga_unpack (
    input wire [31:0]   word_in,
    input wire [2:0]    next_wide_bits,
    input wire          next_hgr_bit,
    input wire          previous_hgr_bit,
    input wire          first_word,
    input wire          last_word,
    input wire          wide_mode,
    input wire [4:0]    position,
    output wire         mono_bit,
    output wire         hgr_bit,
    output wire         hgr_previous,
    output wire         hgr_next,
    output wire         hgr_colour_select,
    output wire [3:0]   serial_window
);
    wire [13:0]         native_bits = {word_in[30:24], word_in[14:8]};
    wire [27:0]         wide_bits   = {word_in[30:24], word_in[22:16],
                                      word_in[14:8], word_in[6:0]};
    wire [30:0]         lookahead   = {last_word ? 3'd0 : next_wide_bits, wide_bits};
    wire [3:0]          native_pos  = position[4:1];
    wire                _unused_aux_high = ^{word_in[23], word_in[7]};

    assign hgr_bit           = native_bits[native_pos];
    assign hgr_previous      = (native_pos == 4'd0) ?
                               (!first_word && previous_hgr_bit) :
                               native_bits[native_pos - 4'd1];
    assign hgr_next          = (native_pos == 4'd13) ?
                               (!last_word && next_hgr_bit) :
                               native_bits[native_pos + 4'd1];
    assign hgr_colour_select = position[4:1] >= 4'd7 ? word_in[31] : word_in[15];
    assign mono_bit          = wide_mode ? wide_bits[position] : hgr_bit;
    assign serial_window    = {lookahead[position], lookahead[position + 5'd1],
                               lookahead[position + 5'd2], lookahead[position + 5'd3]};
endmodule
