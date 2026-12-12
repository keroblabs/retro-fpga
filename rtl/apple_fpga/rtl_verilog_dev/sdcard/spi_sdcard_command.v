// Five-byte command loader. Extra writes deliberately continue shifting/CRCing.
module spi_sdcard_command (
	input  wire         clk,
	input  wire         reset_n,
	input  wire         begin_load,
	input  wire         load_byte,
	input  wire [7:0]   data,
	output reg  [39:0]  command,
	output wire [7:0]   crc_byte
);

reg         first_byte;
reg  [6:0]  crc;
wire [7:0]  framed_byte       = first_byte ? {2'b01, data[5:0]} : data;

// Eight combinational LFSR steps, polynomial x^7 + x^3 + 1.
wire [6:0]  crc_step [0:8];
assign crc_step[0] = crc;
genvar      bit_index;
generate
	for (bit_index = 0; bit_index < 8; bit_index = bit_index + 1) begin : g_crc7
		assign crc_step[bit_index+1] = {crc_step[bit_index][5:0], 1'b0} ^ ((crc_step[bit_index][6] ^ framed_byte[7-bit_index]) ? 7'h09 : 7'h00);
	end
endgenerate

assign crc_byte = {crc, 1'b1};

always @(posedge clk or negedge reset_n) begin
	if (!reset_n) begin
		command    <= 40'd0;
		crc        <= 7'd0;
		first_byte <= 1'b1;
	end else if (begin_load) begin
		command    <= 40'd0;
		crc        <= 7'd0;
		first_byte <= 1'b1;
	end else if (load_byte) begin
		command    <= {command[31:0], framed_byte};
		crc        <= crc_step[8];
		first_byte <= 1'b0;
	end
end

endmodule
