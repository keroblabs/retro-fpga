module apple_vga_fetch (
    input wire          clk,
    input wire          reset_n,

    input wire          frame_start,
    input wire          source_start,
    input wire          source_end,
    input wire [7:0]    source_line,

    // The live controls are sampled once, before the first word request.
    // Bit layout is defined by apple_vga_memory's live/fetch concatenations.
    input wire [8:0]    live_controls,
    output reg [8:0]    fetch_controls,
    input wire          fetch_lores,

    output wire         fetch_req,
    output reg [7:0]    fetch_apple_line,

    output reg [4:0]    fetch_word,
    input wire [31:0]   video_data,
    input wire          video_data_valid,
    input wire          dhires_enable,
    input wire          color_enable,

    output wire         write_enable,
    output wire [5:0]   write_address,
    output wire [31:0]  write_data,

    output reg          display_valid,
    output reg          display_bank,
    output reg          display_dhires_enable,
    output reg          display_color_enable,
    output reg          display_lores,
    
    output reg          video_underrun,
    output reg          fetch_error
);
    localparam [1:0]    ST_IDLE    = 2'd0,
                        ST_REQUEST = 2'd1,
                        ST_GAP     = 2'd2;
    reg [1:0]           state,

                        bank_full;
    reg [7:0]           bank_line [0:1];
    reg                 bank_dhires_enable [0:1];
    reg                 bank_color_enable [0:1];
    reg                 bank_lores [0:1];
    reg [1:0]           bank_epoch;
    reg [8:0]           next_line;
    reg                 fill_dhires_enable,
                        fill_color_enable,
                        fill_bank,
                        fill_bad,
                        frame_epoch,
                        restart_pending;
    wire                free_bank0 = !bank_full[0] && (!display_valid || display_bank);
    wire                free_bank1 = !bank_full[1] && (!display_valid || !display_bank);
    wire                match_bank0 = bank_full[0] && (bank_line[0] == source_line) &&
                                      (bank_epoch[0] == frame_epoch);
    wire                match_bank1 = bank_full[1] && (bank_line[1] == source_line) &&
                                      (bank_epoch[1] == frame_epoch);
    wire                metadata_match = (dhires_enable == fill_dhires_enable) &&
                                         (color_enable == fill_color_enable);

    assign fetch_req     = reset_n && (state == ST_REQUEST);
    assign write_enable  = reset_n && (state == ST_REQUEST) && video_data_valid &&
                           !fill_bad && !restart_pending && !frame_start &&
                           ((fetch_word == 5'd0) || metadata_match);
    assign write_address = (fill_bank ? 6'd20 : 6'd0) + {1'b0, fetch_word};
    assign write_data    = video_data;

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            state            <= ST_IDLE;
            bank_full        <= 2'b00;
            bank_line[0]     <= 8'd0;
            bank_line[1]     <= 8'd0;
            bank_dhires_enable[0] <= 1'b0;
            bank_dhires_enable[1] <= 1'b0;
            bank_color_enable[0]  <= 1'b0;
            bank_color_enable[1]  <= 1'b0;
            bank_lores[0]     <= 1'b0;
            bank_lores[1]     <= 1'b0;
            fetch_controls    <= 9'd0;
            bank_epoch       <= 2'b00;
            next_line        <= 9'd0;
            fill_dhires_enable <= 1'b0;
            fill_color_enable  <= 1'b0;
            fill_bank        <= 1'b0;
            fill_bad         <= 1'b0;
            frame_epoch      <= 1'b0;
            restart_pending  <= 1'b0;
            fetch_apple_line <= 8'd0;
            fetch_word       <= 5'd0;
            display_valid    <= 1'b0;
            display_bank     <= 1'b0;
            display_dhires_enable <= 1'b0;
            display_color_enable  <= 1'b0;
            display_lores    <= 1'b0;
            video_underrun   <= 1'b0;
            fetch_error      <= 1'b0;
        end else begin
            if (video_data_valid && (state != ST_REQUEST)) fetch_error <= 1'b1;

            if (restart_pending && (state == ST_IDLE)) begin
                restart_pending <= 1'b0;
                frame_epoch     <= !frame_epoch;
                bank_full       <= 2'b00;
                next_line       <= 9'd0;
                fill_bad        <= 1'b0;
            end else begin
                case (state)
                    ST_IDLE: begin
                        if (!frame_start && (next_line < 9'd192) &&
                            (free_bank0 || free_bank1)) begin
                            fill_bank                    <= !free_bank0;
                            bank_line[!free_bank0]        <= next_line[7:0];
                            bank_epoch[!free_bank0]       <= frame_epoch;
                            fetch_apple_line             <= next_line[7:0];
                            fetch_word                   <= 5'd0;
                            fetch_controls               <= live_controls;
                            fill_bad                     <= 1'b0;
                            next_line                    <= next_line + 9'd1;
                            state                        <= ST_REQUEST;
                        end
                    end
                    ST_REQUEST: begin
                        if (video_data_valid) begin
                            if (restart_pending || frame_start) begin
                                state <= ST_IDLE;
                            end else begin
                                if (fetch_word == 5'd0) begin
                                    fill_dhires_enable <= dhires_enable;
                                    fill_color_enable  <= color_enable;
                                end else if (!metadata_match) begin
                                    fill_bad    <= 1'b1;
                                    fetch_error <= 1'b1;
                                end
                                if (fetch_word == 5'd19) begin
                                    bank_full[fill_bank] <= !fill_bad && metadata_match;
                                    bank_dhires_enable[fill_bank] <= fill_dhires_enable;
                                    bank_color_enable[fill_bank]  <= fill_color_enable;
                                    bank_lores[fill_bank] <= fetch_lores;
                                    state                <= ST_IDLE;
                                end else begin
                                    fetch_word <= fetch_word + 5'd1;
                                    state      <= ST_GAP;
                                end
                            end
                        end
                    end
                    ST_GAP: state <= restart_pending ? ST_IDLE : ST_REQUEST;
                    default: state <= ST_IDLE;
                endcase
            end

            if (source_start && !restart_pending && !frame_start) begin
                display_valid <= match_bank0 || match_bank1;
                if (match_bank0 || match_bank1) begin
                    display_bank <= !match_bank0;
                    display_dhires_enable <= bank_dhires_enable[!match_bank0];
                    display_color_enable  <= bank_color_enable[!match_bank0];
                    display_lores <= bank_lores[!match_bank0];
                end else begin
                    video_underrun <= 1'b1;
                end
                if (bank_full[0] && (bank_line[0] < source_line)) bank_full[0] <= 1'b0;
                if (bank_full[1] && (bank_line[1] < source_line)) bank_full[1] <= 1'b0;
                if (next_line <= {1'b0, source_line}) next_line <= {1'b0, source_line} + 9'd1;
            end

            if (source_end) begin
                display_valid <= 1'b0;
                if (bank_full[0] && (bank_line[0] <= source_line)) bank_full[0] <= 1'b0;
                if (bank_full[1] && (bank_line[1] <= source_line)) bank_full[1] <= 1'b0;
            end

            if (frame_start) begin
                restart_pending <= 1'b1;
                bank_full       <= 2'b00;
                display_valid   <= 1'b0;
                fill_bad        <= 1'b1;
            end
        end
    end
endmodule
