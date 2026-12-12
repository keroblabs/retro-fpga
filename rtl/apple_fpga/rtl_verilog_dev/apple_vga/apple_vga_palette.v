module apple_vga_palette (
    input wire [3:0]    palette_index,
    output reg [11:0]   rgb
);
    always @* begin
        case (palette_index)
            4'h0: rgb = 12'h000;
            4'h1: rgb = 12'h906;
            4'h2: rgb = 12'h22e;
            4'h3: rgb = 12'hc3f;
            4'h4: rgb = 12'h080;
            4'h5: rgb = 12'h888;
            4'h6: rgb = 12'h09f;
            4'h7: rgb = 12'haaf;
            4'h8: rgb = 12'h640;
            4'h9: rgb = 12'hf50;
            4'ha: rgb = 12'h888;
            4'hb: rgb = 12'hf8e;
            4'hc: rgb = 12'h1d0;
            4'hd: rgb = 12'hdd0;
            4'he: rgb = 12'h7fd;
            4'hf: rgb = 12'hfff;
        endcase
    end
endmodule
