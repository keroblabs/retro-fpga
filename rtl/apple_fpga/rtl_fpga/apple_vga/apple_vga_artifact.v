module apple_vga_artifact (
    input wire          dhires_enable,
    input wire          color_enable,
    input wire          mono_bit,
    input wire          hgr_bit,
    input wire          hgr_prev2,
    input wire          hgr_previous,
    input wire          hgr_next,
    input wire          hgr_next2,
    input wire          hgr_colour_select,
    input wire          native_odd,
    input wire [3:0]    serial_window,
    input wire [1:0]    serial_phase,
    output reg [3:0]    palette_index
);
    reg [3:0]           pattern;

    always @* begin
        pattern       = serial_window;
        palette_index = 4'd0;
        case ({dhires_enable, color_enable})
            2'b00, 2'b10: palette_index = mono_bit ? 4'hf : 4'h0;
            2'b01: begin
                if (hgr_bit) begin
                    if (hgr_previous || hgr_next) begin
                        palette_index = 4'hf;
                    end else begin
                        case ({hgr_colour_select, native_odd})
                            2'b00: palette_index = 4'h3;
                            2'b01: palette_index = 4'hc;
                            2'b10: palette_index = 4'h6;
                            2'b11: palette_index = 4'h9;
                        endcase
                    end
                end else if (hgr_previous && hgr_next && !(hgr_prev2 && hgr_next2)) begin
                    case ({hgr_colour_select, ~native_odd})
                        2'b00: palette_index = 4'h3;
                        2'b01: palette_index = 4'hc;
                        2'b10: palette_index = 4'h6;
                        2'b11: palette_index = 4'h9;
                    endcase
                end else begin
                    palette_index = 4'h0;
                end
            end
            2'b11: begin
                case (serial_phase)
                    2'd0: pattern = serial_window;
                    2'd1: pattern = {serial_window[0], serial_window[3:1]};
                    2'd2: pattern = {serial_window[1:0], serial_window[3:2]};
                    2'd3: pattern = {serial_window[2:0], serial_window[3]};
                endcase
                palette_index = {pattern[1], pattern[2], pattern[3], pattern[0]};
            end
        endcase
    end
endmodule
