module video_data #(
    parameter           CHAR_ROM_FILE = "./charmap.hex"
) (
    input  wire         clk,
    input  wire         reset_n,

    // Sampled flash state (~2 Hz), synchronous to clk.
    input  wire         flash_clk,
    
    // Effective controls for the requested line, including mixed mode.
    input  wire         SW_HIRES,
    input  wire         SW_TEXT,
    input  wire         SW_ALTCHAR,

    input  wire         fetch_req,
    input  wire [2:0]   video_char_line,

    input wire [31:0]   video_data_in,
    input wire          video_data_valid_in,

    output reg [31:0]   video_data_out,
    output reg          video_data_valid_out

);

    localparam [2:0]    ST_IDLE = 3'd0,
                        ST_WAIT_DATA = 3'd1,
                        ST_READ_AUX = 3'd2,
                        ST_READ_MAIN = 3'd3,
                        ST_READ_AUX_NEXT = 3'd4,
                        ST_READ_MAIN_NEXT = 3'd5,
                        ST_DRAIN = 3'd6,
                        ST_WAIT_RELEASE = 3'd7;
    reg [2:0]          state,
                        char_line;
    reg [31:0]         packed_data;
    reg                 text_pending,
                        alternate_pending,
                        flash_pending;
    reg [7:0]          cur_byte;
    wire [7:0]         char_rom_q;
    wire                text_request = SW_TEXT && !SW_HIRES;
    wire                accept_data = video_data_valid_in &&
                                      ((state == ST_WAIT_DATA) ||
                                       ((state == ST_IDLE) && fetch_req));
    wire                char_rom_rden = (state == ST_READ_AUX) ||
                                        (state == ST_READ_MAIN) ||
                                        (state == ST_READ_AUX_NEXT) ||
                                        (state == ST_READ_MAIN_NEXT);
    // Normal characters never flash. Only $40-$7F with ALTCHAR off
    // alternate between inverse and normal ROM banks.
    wire                normal_glyph = cur_byte[7] |
                              (cur_byte[6] & ~alternate_pending & flash_pending);
    wire [11:0]         char_rom_addr = {
            alternate_pending,
            normal_glyph,
            cur_byte[6] & (cur_byte[7] | alternate_pending),
            cur_byte[5:0],
            char_line
        };

    always @* begin
        case (state)
            ST_READ_MAIN:      cur_byte = packed_data[15:8];
            ST_READ_AUX_NEXT:  cur_byte = packed_data[23:16];
            ST_READ_MAIN_NEXT: cur_byte = packed_data[31:24];
            default:           cur_byte = packed_data[7:0];
        endcase
    end

    prom #(
        .DATA_WIDTH     (8),
        .DEPTH          (4096),
        .INIT_FILE      (CHAR_ROM_FILE)
    ) u_char_rom (
        .clock          (clk),
        .rdaddress      (char_rom_addr),
        .rden           (char_rom_rden),
        .q              (char_rom_q)
    );

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            state                <= ST_IDLE;
            char_line            <= 3'd0;
            packed_data          <= 32'd0;
            text_pending         <= 1'b0;
            alternate_pending    <= 1'b0;
            flash_pending        <= 1'b0;
            video_data_out       <= 32'd0;
            video_data_valid_out <= 1'b0;
        end else begin
            video_data_valid_out <= 1'b0;
            case (state)
                ST_IDLE: begin
                    if (fetch_req) begin
                        text_pending      <= text_request;
                        alternate_pending <= SW_ALTCHAR;
                        flash_pending     <= flash_clk;
                        char_line         <= video_char_line;
                        state             <= ST_WAIT_DATA;
                    end
                end
                ST_READ_AUX: state <= ST_READ_MAIN;
                ST_READ_MAIN: begin
                    packed_data[7:0] <= char_rom_q;
                    state <= ST_READ_AUX_NEXT;
                end
                ST_READ_AUX_NEXT: begin
                    packed_data[15:8] <= char_rom_q;
                    state <= ST_READ_MAIN_NEXT;
                end
                ST_READ_MAIN_NEXT: begin
                    packed_data[23:16] <= char_rom_q;
                    state <= ST_DRAIN;
                end
                ST_DRAIN: begin
                    video_data_out <= {char_rom_q, packed_data[23:0]};
                    video_data_valid_out <= 1'b1;
                    state <= ST_WAIT_RELEASE;
                end
                ST_WAIT_RELEASE: begin
                    if (!fetch_req) state <= ST_IDLE;
                end
                default: begin
                    state <= ST_WAIT_DATA;
                end
            endcase
            if (accept_data) begin
                packed_data <= video_data_in;
                if ((state == ST_IDLE) ? text_request : text_pending) begin
                    state <= ST_READ_AUX;
                end else begin
                    video_data_out       <= video_data_in;
                    video_data_valid_out <= 1'b1;
                    state <= ST_WAIT_RELEASE;
                end
            end
        end
    end
endmodule
