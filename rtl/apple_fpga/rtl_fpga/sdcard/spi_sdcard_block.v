// Slot 7 SD-card SPI registers ($C0F4-$C0FC). See spi_sdcard_implementation.md for the bus
// contract, register map, supported commands, and firmware initialization.
module spi_sdcard_block #(
	parameter integer CLOCK_HZ            = 100_700_000,
	parameter integer INIT_SPI_HZ         = 400_000,
	parameter integer POWERUP_CYCLES      = (CLOCK_HZ + 999) / 1000,
	parameter integer READ_TIMEOUT_CYCLES = CLOCK_HZ / 5,
	parameter integer BUSY_TIMEOUT_CYCLES = CLOCK_HZ,
	parameter [15:0]  MIN_SPI_DIVIDER     = 16'd0
) (
	input  wire         clk,
	input  wire         reset_n,

	input  wire         C0XX_N,
	input  wire         cpu_phi,
	input  wire [23:0]  cpu_addr,
	input  wire         cpu_rw,
	input  wire [7:0]   cpu_wdata,
	output wire [7:0]   cpu_rdata,
	output wire         spi_bus_cs,

	// Required for $C0F4 bit 4. Tie low on sockets without card detection.
	input  wire         sd_card_detect_n,

	input  wire         m_spi_miso,
	output wire         m_spi_mosi,
	output wire         m_spi_sclk,
	output wire         m_spi_cs
);

localparam integer INITIAL_DIVIDER = (CLOCK_HZ + 2 * INIT_SPI_HZ - 1) / (2 * INIT_SPI_HZ) - 1;
localparam [15:0]  RESET_DIVIDER   = INITIAL_DIVIDER[15:0] < MIN_SPI_DIVIDER ?
									MIN_SPI_DIVIDER : INITIAL_DIVIDER[15:0];

wire [3:0]  reg_offset        = cpu_addr[3:0] - 4'h4;
wire        selected          = !C0XX_N && cpu_addr[23:4] == 20'h00C0F && reg_offset <= 4'h8;
wire        cpu_write         = selected && cpu_phi && !cpu_rw;
wire        cpu_access        = selected && cpu_phi;
wire        control_write     = cpu_write && reg_offset == 4'h0;
wire        engine_busy;
reg         engine_start;
wire        busy              = engine_busy || engine_start;
reg  [8:0]  cpu_buffer_offset;
reg  [15:0] divider;
wire [15:0] transfer_divider;
reg         detect_meta;
reg         detect_sync;
wire [39:0] command;
wire [7:0]  command_crc;
wire [7:0]  response;
wire [7:0]  error;
wire [7:0]  data_token;
wire [9:0]  data_length;
wire [8:0]  engine_raddr;
wire [8:0]  engine_waddr;
wire [7:0]  engine_wdata;
wire        engine_wren;
wire [7:0]  buffer_q;
wire        cpu_buffer_write  = cpu_write && reg_offset == 4'h2 && !busy;
reg  [7:0]  read_data;

generate
	if (MIN_SPI_DIVIDER == 0) begin : g_unrestricted_divider
		assign transfer_divider = divider;
	end else begin : g_limited_divider
		assign transfer_divider = divider < MIN_SPI_DIVIDER ? MIN_SPI_DIVIDER : divider;
	end
endgenerate

assign cpu_rdata  = read_data;
assign spi_bus_cs = selected && cpu_rw;

spi_sdcard_command u_command (
	.clk                  (clk),
	.reset_n              (reset_n),

	.begin_load           (control_write && cpu_wdata[7]),
	.load_byte            (cpu_write && reg_offset == 4'h1),
	.data                 (cpu_wdata),
	.command              (command),
	.crc_byte             (command_crc)
);

pram #(
	.DATA_WIDTH           (8),
	.DEPTH                (512),
	.ADDR_WIDTH           (9)
) u_buffer (
	.clock                (clk),
	.rden                 (1'b1),
	.rdaddress            (busy ? engine_raddr : cpu_buffer_offset),
	.data                 (busy ? engine_wdata : cpu_wdata),
	.wraddress            (busy ? engine_waddr : cpu_buffer_offset),
	.wren                 ((busy && engine_wren) || cpu_buffer_write),
	.q                    (buffer_q)
);

spi_sdcard_engine #(
	.POWERUP_CYCLES       (POWERUP_CYCLES),
	.READ_TIMEOUT_CYCLES  (READ_TIMEOUT_CYCLES),
	.BUSY_TIMEOUT_CYCLES  (BUSY_TIMEOUT_CYCLES),
	.RESET_DIVIDER        (RESET_DIVIDER)
) u_engine (
	.clk                  (clk),
	.reset_n              (reset_n),
	.start                (engine_start),

	.command              (command),
	.command_crc          (command_crc),
	.divider              (transfer_divider),
	.busy                 (engine_busy),
	.response             (response),
	.error                (error),
	.data_token           (data_token),
	.data_length          (data_length),

	.buffer_raddr         (engine_raddr),
	.buffer_rdata         (buffer_q),
	.buffer_waddr         (engine_waddr),
	.buffer_wdata         (engine_wdata),
	.buffer_wren          (engine_wren),

	.miso                 (m_spi_miso),
	.mosi                 (m_spi_mosi),
	.sclk                 (m_spi_sclk),
	.cs                   (m_spi_cs)
);

always @(posedge clk or negedge reset_n) begin
	if (!reset_n) begin
		detect_meta <= 1'b1;
		detect_sync <= 1'b1;
	end else begin
		detect_meta <= sd_card_detect_n;
		detect_sync <= detect_meta;
	end
end

always @(posedge clk or negedge reset_n) begin
	if (!reset_n) begin
		cpu_buffer_offset <= 9'd0;
		divider           <= RESET_DIVIDER;
		engine_start      <= 1'b0;
	end else begin
		engine_start <= 1'b0;
		if (control_write && cpu_wdata[5]) cpu_buffer_offset <= 9'd0;
		else if (cpu_access && reg_offset == 4'h2 && !busy)
			cpu_buffer_offset <= cpu_buffer_offset + 9'd1;

		if (control_write && cpu_wdata[6] && !busy) engine_start <= 1'b1;
		if (cpu_write && !busy) begin
			case (reg_offset)
				4'h4:    divider[7:0]  <= cpu_wdata;
				4'h5:    divider[15:8] <= cpu_wdata;
				default: begin end
			endcase
		end
	end
end

always @* begin
	read_data = 8'hFF;
	if (spi_bus_cs) begin
		case (reg_offset)
			4'h0:    read_data = {1'b0, busy, 1'b0, !detect_sync, 4'd0};
			4'h1:    read_data = response;
			4'h2:    read_data = busy ? 8'hFF : buffer_q;
			4'h3:    read_data = error;
			4'h4:    read_data = divider[7:0];
			4'h5:    read_data = divider[15:8];
			4'h6:    read_data = data_length[7:0];
			4'h7:    read_data = {6'd0, data_length[9:8]};
			4'h8:    read_data = data_token;
			default: read_data = 8'hFF;
		endcase
	end
end

endmodule
