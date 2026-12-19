// IEEE 802.3 Clause 22, 32-bit preamble, MDC <= 1 MHz.
module eth_mdio #(parameter integer CLOCK_HZ = 50350000)(
    input wire clk, reset_n, start, read_op,
    input wire [4:0] reg_addr,
    input wire [15:0] wdata,
    output reg [15:0] rdata,
    output reg busy, error,
    output reg mdc,
    inout wire mdio
);
    localparam integer HALF = (CLOCK_HZ + 1999999)/2000000;
    reg [31:0] div_count;
    reg [63:0] frame;
    reg [5:0] bit_index;
    reg reading;
    (* altera_attribute = "-name SYNCHRONIZER_IDENTIFICATION FORCED_IF_ASYNCHRONOUS" *)
    reg [1:0] mdio_sync;
    assign mdio = busy && !(reading && bit_index <= 17) ? frame[bit_index] : 1'bz;
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) mdio_sync <= 2'b11;
        else mdio_sync <= {mdio_sync[0], mdio};
    end
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            busy <= 0; error <= 0; mdc <= 0; div_count <= 0;
            bit_index <= 0; frame <= 0; reading <= 0; rdata <= 0;
        end else if (!busy) begin
            mdc <= 0;
            if (start) begin
                frame <= {32'hffffffff, 2'b01, read_op ? 2'b10 : 2'b01,
                          5'd1, reg_addr, 2'b10, wdata};
                reading <= read_op; busy <= 1; error <= 0;
                bit_index <= 63; div_count <= HALF-1; rdata <= 0;
            end
        end else if (div_count != 0) div_count <= div_count - 1'b1;
        else begin
            div_count <= HALF-1;
            mdc <= ~mdc;
            if (!mdc) begin
                if (reading && bit_index == 16) error <= mdio_sync[1];
                if (reading && bit_index < 16) rdata <= {rdata[14:0], mdio_sync[1]};
            end else if (bit_index == 0) busy <= 0;
            else bit_index <= bit_index - 1'b1;
        end
    end
endmodule
