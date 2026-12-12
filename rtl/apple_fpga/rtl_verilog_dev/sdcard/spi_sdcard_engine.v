// SD command/response and single-block data sequencing; all logic uses clk.
// Buffer read data is synchronous PRAM output. Write-data reads are prefetched
// during the preceding SPI byte, leaving ample time for the RAM read latency.
module spi_sdcard_engine #(
	parameter integer POWERUP_CYCLES      = 50_000,
	parameter integer READ_TIMEOUT_CYCLES = 10_000_000,
	parameter integer BUSY_TIMEOUT_CYCLES = 50_000_000,
	parameter [15:0]  RESET_DIVIDER       = 16'd62
) (
	input  wire         clk,
	input  wire         reset_n,
	input  wire         start,
	input  wire [39:0]  command,
	input  wire [7:0]   command_crc,
	input  wire [15:0]  divider,
	output wire         busy,
	output reg  [7:0]   response,
	output reg  [7:0]   error,
	output reg  [7:0]   data_token,
	output reg  [9:0]   data_length,
	output reg  [8:0]   buffer_raddr,
	input  wire [7:0]   buffer_rdata,
	output reg  [8:0]   buffer_waddr,
	output reg  [7:0]   buffer_wdata,
	output reg          buffer_wren,
	input  wire         miso,
	output wire         mosi,
	output wire         sclk,
	output reg          cs
);

localparam [4:0]
	POWER_WAIT     = 5'd0,
	STARTUP        = 5'd1,
	IDLE           = 5'd2,
	READY          = 5'd3,
	COMMAND        = 5'd4,
	R1             = 5'd5,
	TAIL           = 5'd6,
	READ_TOKEN     = 5'd7,
	READ_DATA      = 5'd8,
	READ_CRC_H     = 5'd9,
	READ_CRC_L     = 5'd10,
	WRITE_GAP      = 5'd11,
	WRITE_TOKEN    = 5'd12,
	WRITE_DATA     = 5'd13,
	WRITE_CRC_H    = 5'd14,
	WRITE_CRC_L    = 5'd15,
	WRITE_RESPONSE = 5'd16,
	WRITE_BUSY     = 5'd17,
	FINISH         = 5'd18,
	TRAIL          = 5'd19;
localparam [7:0]
	ERR_NONE           = 8'd0,
	ERR_READY_TIMEOUT  = 8'd1,
	ERR_R1_TIMEOUT     = 8'd2,
	ERR_READ_TIMEOUT   = 8'd3,
	ERR_READ_TOKEN     = 8'd4,
	ERR_READ_CRC       = 8'd5,
	ERR_WRITE_CRC      = 8'd6,
	ERR_WRITE_RESPONSE = 8'd7,
	ERR_BUSY_TIMEOUT   = 8'd8,
	ERR_R1             = 8'd9;

reg  [4:0]  state;
reg  [4:0]  previous_state;
reg  [31:0] phase_cycles;
reg  [47:0] packet;
reg  [5:0]  opcode;
reg  [3:0]  byte_count;
reg  [9:0]  target_length;
reg  [15:0] crc16;
reg  [7:0]  received_crc_high;
reg  [15:0] active_divider;
reg         spi_start;
reg  [7:0]  spi_tx;
reg  [7:0]  next_tx;
wire [7:0]  spi_rx;
wire        spi_busy;
wire        spi_done;
wire        can_send          = !spi_busy && !spi_start && !spi_done;
wire        byte_state        = state != POWER_WAIT && state != IDLE && state != FINISH;

assign busy = state != IDLE;

spi_sdcard_byte u_byte (
	.clk                  (clk),
	.reset_n              (reset_n),
	.start                (spi_start),
	.divider              (active_divider),
	.tx_data              (spi_tx),
	.rx_data              (spi_rx),
	.busy                 (spi_busy),
	.done                 (spi_done),
	.miso                 (miso),
	.mosi                 (mosi),
	.sclk                 (sclk)
);

// Shared read/write CRC16, polynomial x^16 + x^12 + x^5 + 1,
// initial value zero, no reflection and no final XOR.
wire [7:0]  crc_input         = state == WRITE_DATA ? buffer_rdata : spi_rx;
wire [15:0] crc_step [0:8];
assign crc_step[0] = crc16 ^ {crc_input, 8'd0};
genvar      bit_index;
generate
	for (bit_index = 0; bit_index < 8; bit_index = bit_index + 1) begin : g_crc16
		assign crc_step[bit_index+1] = {crc_step[bit_index][14:0], 1'b0} ^
			(crc_step[bit_index][15] ? 16'h1021 : 16'h0000);
	end
endgenerate

always @* begin
	case (state)
		COMMAND:     next_tx = packet[47:40];
		WRITE_TOKEN: next_tx = 8'hFE;
		WRITE_DATA:  next_tx = buffer_rdata;
		WRITE_CRC_H: next_tx = crc16[15:8];
		WRITE_CRC_L: next_tx = crc16[7:0];
		default:     next_tx = 8'hFF;
	endcase
end

always @(posedge clk or negedge reset_n) begin
	if (!reset_n) begin
		state             <= POWER_WAIT;
		previous_state    <= POWER_WAIT;
		phase_cycles      <= 32'd0;
		packet            <= 48'd0;
		opcode            <= 6'd0;
		byte_count        <= 4'd0;
		target_length     <= 10'd0;
		crc16             <= 16'd0;
		received_crc_high <= 8'd0;
		active_divider    <= RESET_DIVIDER;
		spi_start         <= 1'b0;
		spi_tx            <= 8'hFF;
		response          <= 8'hFF;
		error             <= ERR_NONE;
		data_token        <= 8'hFF;
		data_length       <= 10'd0;
		buffer_raddr      <= 9'd0;
		buffer_waddr      <= 9'd0;
		buffer_wdata      <= 8'd0;
		buffer_wren       <= 1'b0;
		cs                <= 1'b1;
	end else begin
		spi_start      <= 1'b0;
		buffer_wren    <= 1'b0;
		previous_state <= state;
		if (state != previous_state) phase_cycles <= 32'd0;
		else if (phase_cycles != 32'hFFFFFFFF)
			phase_cycles <= phase_cycles + 32'd1;

		if (byte_state && can_send) begin
			spi_tx    <= next_tx;
			spi_start <= 1'b1;
			if (state == WRITE_DATA) begin
				crc16       <= crc_step[8];
				data_length <= data_length + 10'd1;
				// Prefetch the following byte while this one is on the wire.
				buffer_raddr <= buffer_raddr + 9'd1;
			end
		end

		case (state)
			POWER_WAIT: if (phase_cycles >= POWERUP_CYCLES - 1) begin
				state      <= STARTUP;
				byte_count <= 4'd0;
			end
			STARTUP: if (spi_done) begin
				if (byte_count == 4'd9) state <= IDLE;
				else byte_count <= byte_count + 4'd1;
			end
			IDLE: if (start) begin
				// Snapshot the command; firmware can prepare the next one.
				packet         <= {command, command_crc};
				opcode         <= command[37:32];
				active_divider <= divider;
				byte_count     <= 4'd0;
				target_length  <= 10'd0;
				data_length    <= 10'd0;
				crc16          <= 16'd0;
				buffer_raddr   <= 9'd0;
				response       <= 8'hFF;
				data_token     <= 8'hFF;
				error          <= ERR_NONE;
				cs             <= 1'b0;
				if (command[37:32] == 6'd0) state <= COMMAND;
				else state <= READY;
			end
			READY: if (spi_done) begin
				if (spi_rx == 8'hFF) state <= COMMAND;
				else if (phase_cycles >= BUSY_TIMEOUT_CYCLES - 1) begin
					error <= ERR_READY_TIMEOUT;
					state <= FINISH;
				end
			end
			COMMAND: if (spi_done) begin
				packet <= {packet[39:0], 8'hFF};
				if (byte_count == 4'd5) begin
					byte_count <= 4'd0;
					state      <= R1;
				end else byte_count <= byte_count + 4'd1;
			end
			R1: if (spi_done) begin
				if (!spi_rx[7]) begin
					response <= spi_rx;
					if (spi_rx[6:1] != 6'd0) begin
						error <= ERR_R1;
						state <= FINISH;
					end else begin
						case (opcode)
							6'd8, 6'd58: begin
								target_length <= 10'd4;
								state         <= TAIL;
							end
							6'd13: begin
								target_length <= 10'd1;
								state         <= TAIL;
							end
							6'd9, 6'd10, 6'd17, 6'd24: begin
								if (spi_rx != 8'd0) begin
									error <= ERR_R1;
									state <= FINISH;
								end else if (opcode == 6'd24) state <= WRITE_GAP;
								else begin
									target_length <= opcode == 6'd17 ? 10'd512 : 10'd16;
									state         <= READ_TOKEN;
								end
							end
							6'd38:   state <= WRITE_BUSY;
							default: state <= FINISH;
						endcase
					end
				end else if (byte_count == 4'd9) begin
					error <= ERR_R1_TIMEOUT;
					state <= FINISH;
				end else byte_count <= byte_count + 4'd1;
			end
			TAIL: if (spi_done) begin
				buffer_wren  <= 1'b1;
				buffer_waddr <= data_length[8:0];
				buffer_wdata <= spi_rx;
				data_length  <= data_length + 10'd1;
				if (data_length + 10'd1 == target_length) state <= FINISH;
			end
			READ_TOKEN: if (spi_done) begin
				if (spi_rx == 8'hFE) begin
					data_token <= spi_rx;
					state      <= READ_DATA;
				end else if (spi_rx != 8'hFF) begin
					data_token <= spi_rx;
					error      <= ERR_READ_TOKEN;
					state      <= FINISH;
				end else if (phase_cycles >= READ_TIMEOUT_CYCLES - 1) begin
					error <= ERR_READ_TIMEOUT;
					state <= FINISH;
				end
			end
			READ_DATA: if (spi_done) begin
				buffer_wren  <= 1'b1;
				buffer_waddr <= data_length[8:0];
				buffer_wdata <= spi_rx;
				crc16        <= crc_step[8];
				data_length  <= data_length + 10'd1;
				if (data_length + 10'd1 == target_length) state <= READ_CRC_H;
			end
			READ_CRC_H: if (spi_done) begin
				received_crc_high <= spi_rx;
				state             <= READ_CRC_L;
			end
			READ_CRC_L: if (spi_done) begin
				if ({received_crc_high, spi_rx} != crc16) error <= ERR_READ_CRC;
				state <= FINISH;
			end
			WRITE_GAP: if (spi_done) state <= WRITE_TOKEN;
			WRITE_TOKEN: if (spi_done) state <= WRITE_DATA;
			WRITE_DATA: if (spi_done && data_length == 10'd512) state <= WRITE_CRC_H;
			WRITE_CRC_H: if (spi_done) state <= WRITE_CRC_L;
			WRITE_CRC_L: if (spi_done) begin
				byte_count <= 4'd0;
				state      <= WRITE_RESPONSE;
			end
			WRITE_RESPONSE: if (spi_done) begin
				if (spi_rx != 8'hFF) begin
					data_token <= spi_rx;
					case (spi_rx & 8'h1F)
						8'h05:   error <= ERR_NONE;
						8'h0B:   error <= ERR_WRITE_CRC;
						default: error <= ERR_WRITE_RESPONSE;
					endcase
					state <= WRITE_BUSY;
				end else if (byte_count == 4'd9) begin
					error <= ERR_WRITE_RESPONSE;
					state <= FINISH;
				end else byte_count <= byte_count + 4'd1;
			end
			WRITE_BUSY: if (spi_done) begin
				if (spi_rx == 8'hFF) state <= FINISH;
				else if (phase_cycles >= BUSY_TIMEOUT_CYCLES - 1) begin
					error <= ERR_BUSY_TIMEOUT;
					state <= FINISH;
				end
			end
			FINISH: begin
				cs    <= 1'b1;
				state <= TRAIL;
			end
			TRAIL: if (spi_done) state <= IDLE;
			default: state <= FINISH;
		endcase
	end
end

endmodule
