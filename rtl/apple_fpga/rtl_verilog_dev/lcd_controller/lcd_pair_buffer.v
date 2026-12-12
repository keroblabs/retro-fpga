// One panel-half stream: two banks of 56 bits, two 28-bit writes per bank.
// The read bank is shifted four bits per CP2 falling edge (14 groups).
// The write bank may be filled while the opposite bank is being read.
// All state is synchronous to clk; wr_en and pop are one-clk enables.
module lcd_pair_buffer (
    input  wire        clk,
    input  wire        reset_n,
    input  wire        flush,
    input  wire        wr_en,
    input  wire [27:0] wr_pixels,
    input  wire        pop,
    output wire        can_write,
    output wire [3:0]  lcd_nibble,
    output reg         underrun
);
    reg [55:0] bank0;
    reg [55:0] bank1;
    reg [1:0]  ready;
    reg        wr_bank;
    reg        wr_second;
    reg        rd_bank;
    reg [3:0]  rd_group;

    assign can_write = !ready[wr_bank];

    wire [3:0] pixel_bits = !ready[rd_bank] ? 4'b0000 :
                             rd_bank ? bank1[3:0] : bank0[3:0];

    // LCD bus order is DU3 = leftmost, DU0 = rightmost.
    // The fetched pixel block has pixel 0 in bit 0.
    assign lcd_nibble = {pixel_bits[0], pixel_bits[1],
                         pixel_bits[2], pixel_bits[3]};

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            bank0     <= 56'b0;
            bank1     <= 56'b0;
            ready     <= 2'b00;
            wr_bank   <= 1'b0;
            wr_second <= 1'b0;
            rd_bank   <= 1'b0;
            rd_group  <= 4'd0;
            underrun  <= 1'b0;
        end else if (flush) begin
            bank0     <= 56'b0;
            bank1     <= 56'b0;
            ready     <= 2'b00;
            wr_bank   <= 1'b0;
            wr_second <= 1'b0;
            rd_bank   <= 1'b0;
            rd_group  <= 4'd0;
        end else begin
            if (wr_en && can_write) begin
                if (!wr_second) begin
                    if (wr_bank)
                        bank1[27:0] <= wr_pixels;
                    else
                        bank0[27:0] <= wr_pixels;
                    wr_second <= 1'b1;
                end else begin
                    if (wr_bank)
                        bank1[55:28] <= wr_pixels;
                    else
                        bank0[55:28] <= wr_pixels;
                    ready[wr_bank] <= 1'b1;
                    wr_second <= 1'b0;
                    wr_bank <= ~wr_bank;
                end
            end

            if (pop) begin
                if (ready[rd_bank]) begin
                    if (rd_bank)
                        bank1 <= bank1 >> 4;
                    else
                        bank0 <= bank0 >> 4;
                end else begin
                    underrun <= 1'b1;
                end

                if (rd_group == 4'd13) begin
                    rd_group <= 4'd0;
                    ready[rd_bank] <= 1'b0;
                    rd_bank <= ~rd_bank;
                end else begin
                    rd_group <= rd_group + 4'd1;
                end
            end
        end
    end
endmodule
