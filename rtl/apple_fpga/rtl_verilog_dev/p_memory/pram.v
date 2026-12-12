module pram #(
    parameter integer DATA_WIDTH = 8,
    parameter integer DEPTH = 256,
    parameter integer ADDR_WIDTH = (DEPTH > 1) ? $clog2(DEPTH) : 1
) (
    input  wire                  clock,
    input  wire [DATA_WIDTH-1:0] data,
    input  wire [ADDR_WIDTH-1:0] rdaddress,
    input  wire                  rden,
    input  wire [ADDR_WIDTH-1:0] wraddress,
    input  wire                  wren,
    output reg  [DATA_WIDTH-1:0] q
);
    reg [DATA_WIDTH-1:0] mem [0:DEPTH-1];

    always @(posedge clock) begin
        if (wren) begin
            mem[wraddress] <= data;
        end
    end

    always @(posedge clock) begin
        if (rden) begin
            q <= mem[rdaddress];
        end
    end
endmodule
