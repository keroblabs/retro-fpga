module video_addr_gen (
    input wire [7:0]    fetch_apple_line,
    input wire [4:0]    fetch_word,

    input  wire         SW_PAGE2,
    input  wire         SW_HIRES_eff,   // post mixed-mode override
    input  wire         SW_TEXT_eff,    // post mixed-mode override
    input  wire [3:0]   mem_instance,

    output wire [23:0]  video_logical_addr,
    output wire [2:0]   video_char_line
);

    // LoRes / Text base
    wire [15:0] base_text = {
        4'b0000,
        SW_PAGE2, ~SW_PAGE2,
        fetch_apple_line[5:3],
        fetch_apple_line[7:6], fetch_apple_line[7:6],
        3'b000
    };

    // HiRes / DHiRes base
    wire [15:0] base_hires = {
        1'b0,
	    SW_PAGE2, ~SW_PAGE2,
        fetch_apple_line[2:0],
        fetch_apple_line[5:3],
        fetch_apple_line[7:6], fetch_apple_line[7:6],
        3'b000
    };

    wire [15:0] base = (SW_HIRES_eff ? base_hires : base_text) + {10'b000000000, fetch_word, 1'b0};

    assign video_logical_addr   = {mem_instance, 3'b000, base, 1'b0};
    assign video_char_line      = SW_TEXT_eff ? fetch_apple_line[2:0] : 3'b000;

endmodule

