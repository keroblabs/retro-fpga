// SPI mode 0, MSB first. One half-period is divider + 1 system clocks.
// done pulses only after the eighth falling edge; SCK is then low again.
module spi_sdcard_byte (
	input  wire         clk,
	input  wire         reset_n,
	input  wire         start,
	input  wire [15:0]  divider,
	input  wire [7:0]   tx_data,
	output reg  [7:0]   rx_data,
	output reg          busy,
	output reg          done,
	input  wire         miso,
	output reg          mosi,
	output reg          sclk
);

reg  [15:0] ticks;
reg  [6:0]  tx_shift;
reg  [7:0]  rx_shift;
reg  [2:0]  bit_index;

always @(posedge clk or negedge reset_n) begin
	if (!reset_n) begin
		ticks     <= 16'd0;
		tx_shift  <= 7'h7F;
		rx_shift  <= 8'd0;
		bit_index <= 3'd0;
		rx_data   <= 8'hFF;
		busy      <= 1'b0;
		done      <= 1'b0;
		mosi      <= 1'b1;
		sclk      <= 1'b0;
	end else begin
		done <= 1'b0;
		if (!busy) begin
			if (start) begin
				ticks     <= divider;
				tx_shift  <= tx_data[6:0];
				rx_shift  <= 8'd0;
				bit_index <= 3'd0;
				busy      <= 1'b1;
				mosi      <= tx_data[7];
			end
		end else if (ticks != 16'd0) begin
			ticks <= ticks - 16'd1;
		end else begin
			ticks <= divider;
			if (!sclk) begin
				sclk     <= 1'b1;
				rx_shift <= {rx_shift[6:0], miso};
			end else begin
				sclk <= 1'b0;
				if (bit_index == 3'd7) begin
					rx_data <= rx_shift;
					busy    <= 1'b0;
					done    <= 1'b1;
					mosi    <= 1'b1;
				end else begin
					bit_index <= bit_index + 3'd1;
					tx_shift  <= {tx_shift[5:0], 1'b1};
					mosi      <= tx_shift[6];
				end
			end
		end
	end
end

endmodule
