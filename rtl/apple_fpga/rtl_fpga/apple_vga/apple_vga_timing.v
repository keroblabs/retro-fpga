module apple_vga_timing (
    input wire          clk,
    input wire          reset_n,
    input wire          pixel_ce,
    output reg [9:0]    h_count,
    output reg [9:0]    v_count,
    output wire         hsync_n,
    output wire         vsync_n,
    output wire         display_enable,
    output wire         image_active,
    output wire [9:0]   image_x,
    output wire [7:0]   apple_line,
    output wire         source_start,
    output wire         source_end,
    output wire         frame_start
);
    wire                image_row = (v_count >= 10'd48) && (v_count < 10'd432);

    // Raw raster qualifiers. The parent delays RGB, negative-polarity sync
    // and display_enable through identical three-stage pixel_ce pipelines.
    // DE intentionally covers ALL 640 x 480 active raster pixels, including
    // the Apple-image borders: a VGA-to-SDL observer uses it for full frames.
    assign hsync_n         = !((h_count >= 10'd656) && (h_count < 10'd752));
    assign vsync_n         = !((v_count >= 10'd490) && (v_count < 10'd492));
    assign display_enable  = (h_count < 10'd640) && (v_count < 10'd480);
    assign image_active    = image_row && (h_count >= 10'd40) && (h_count < 10'd600);
    assign image_x         = image_active ? h_count - 10'd40 : 10'd0;
    assign apple_line      = image_row ? v_count[8:1] - 8'd24 : 8'd0;
    assign source_start    = pixel_ce && image_row && !v_count[0] && (h_count == 10'd0);
    assign source_end      = pixel_ce && image_row && v_count[0] && (h_count == 10'd799);
    assign frame_start     = pixel_ce && (h_count == 10'd799) && (v_count == 10'd524);

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            h_count <= 10'd0;
            v_count <= 10'd0;
        end else if (pixel_ce) begin
            if (h_count == 10'd799) begin
                h_count <= 10'd0;
                v_count <= (v_count == 10'd524) ? 10'd0 : v_count + 10'd1;
            end else begin
                h_count <= h_count + 10'd1;
            end
        end
    end
endmodule
