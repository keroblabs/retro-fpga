module prom #(
    parameter integer DATA_WIDTH = 8,
    parameter integer DEPTH = 256,
    parameter integer ADDR_WIDTH = (DEPTH > 1) ? $clog2(DEPTH) : 1,
    parameter         INIT_FILE = ""
) (
    input  wire                  clock,
    input  wire [ADDR_WIDTH-1:0] rdaddress,
    input  wire                  rden,
    output reg  [DATA_WIDTH-1:0] q
);
    reg [DATA_WIDTH-1:0] mem [0:DEPTH-1];

    initial begin
        if (INIT_FILE != "") begin
            $readmemh(INIT_FILE, mem);
        end
    end

    always @(posedge clock) begin
        if (rden) begin
            q <= mem[rdaddress];
        end
    end
endmodule
