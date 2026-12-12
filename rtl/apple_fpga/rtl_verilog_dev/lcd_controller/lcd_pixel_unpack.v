// Expand one shuffled {MAIN+1,AUX+1,MAIN,AUX} 32-bit word to 28 pixels.
// Each 7-bit field is sent LSB first, pixel 0 in pixels[0].
// wide_mode=1: AUX, MAIN, AUX+1, MAIN+1 (560-pixel source).
// wide_mode=0: MAIN, MAIN, MAIN+1, MAIN+1 (280 -> 560).
// The repeated MAIN pixels are duplicated bit-by-bit, not by 7-bit group.
module lcd_pixel_unpack (
    input  wire [31:0] word_in,
    input  wire        wide_mode,
    output reg  [27:0] pixels
);
    integer i;
    always @* begin
        pixels = 28'b0;
        if (wide_mode) begin
            pixels = {word_in[30:24], word_in[22:16],
                      word_in[14:8],  word_in[6:0]};
        end else begin
            for (i = 0; i < 7; i = i + 1) begin
                pixels[2*i]       = word_in[8+i];
                pixels[2*i+1]     = word_in[8+i];
                pixels[14+2*i]    = word_in[24+i];
                pixels[14+2*i+1]  = word_in[24+i];
            end
        end
    end
endmodule
