module apple_vga_lores (
    input wire [31:0]   word_in,
    input wire          wide_mode,
    input wire [4:0]    position,
    input wire          lower_half,
    output reg [11:0]   rgb
);
    reg [7:0]           colour_byte;
    wire [3:0]          colour_index = lower_half ? colour_byte[7:4] : colour_byte[3:0];

    always @* begin
        if (wide_mode) begin
            if (position < 5'd7) colour_byte = word_in[7:0];
            else if (position < 5'd14) colour_byte = word_in[15:8];
            else if (position < 5'd21) colour_byte = word_in[23:16];
            else colour_byte = word_in[31:24];
        end else begin
            colour_byte = (position < 5'd14) ? word_in[15:8] : word_in[31:24];
        end
    end

    always @* begin
        case (colour_index)
            4'h0: rgb = 12'h000;
            4'h1: rgb = 12'h805;
            4'h2: rgb = 12'h30d;
            4'h3: rgb = 12'hc1f;
            4'h4: rgb = 12'h061;
            4'h5: rgb = 12'h777;
            4'h6: rgb = 12'h18f;
            4'h7: rgb = 12'ha9f;
            4'h8: rgb = 12'h440;
            4'h9: rgb = 12'he50;
            4'ha: rgb = 12'hbbb;
            4'hb: rgb = 12'hf7d;
            4'hc: rgb = 12'h1c0;
            4'hd: rgb = 12'hcc1;
            4'he: rgb = 12'h4f8;
            4'hf: rgb = 12'hfff;
            default: rgb = 12'h000;
        endcase
    end
endmodule
