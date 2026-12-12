module apple_vga_line_buffer (
    input wire          clk,
    input wire          write_enable,
    input wire [5:0]    write_address,
    input wire [31:0]   write_data,
    input wire          read_enable,
    input wire [5:0]    read_address,
    output reg [31:0]   read_data
);
    reg [31:0]          words [0:39];

    always @(posedge clk) begin
        if (write_enable) words[write_address] <= write_data;
        if (read_enable) read_data <= words[read_address];
    end
endmodule
