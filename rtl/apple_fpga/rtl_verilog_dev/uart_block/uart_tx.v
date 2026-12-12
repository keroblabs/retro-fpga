module uart_tx (
    input           clk_i,
    input           reset_i,

    input           tx_req_i,
    input  [7:0]    tx_byte_i,
    input [15:0]    baud_div_i,

    input           uart_tx_ack_i,
    output          tx_done_o,

    output          uart_clk_o,
    output          tx_busy_o,
    output          uart_tx_pin_o
);

//////////////////////////////////////////////////////////////////////////////////////

`include "uart_types.vh"

//////////////////////////////////////////////////////////////////////////////////////

reg [15:0]  uart_delay_d;
reg [1:0]   state_d;
reg [7:0]   reg_shift_d;
reg         busy_d;
reg         uart_tx_pin_d;
reg [3:0]   shift_cnt_d;
reg         uart_clk_d;
reg         tx_done_d;

wire [15:0] half_baud;

//////////////////////////////////////////////////////////////////////////////////////

assign      half_baud       = {LOW, baud_div_i[15:1]};

assign      tx_busy_o       = busy_d;
assign      uart_tx_pin_o   = uart_tx_pin_d;
assign      uart_clk_o      = uart_clk_d;

assign      tx_done_o       = tx_done_d;

//////////////////////////////////////////////////////////////////////////////////////

always @(posedge clk_i) begin
    if (~reset_i) begin
        uart_delay_d        <= 16'd0;
        state_d             <= ST_IDLE;
        reg_shift_d         <= 8'd0;
        busy_d              <= LOW;
        uart_tx_pin_d       <= HIGH;
        shift_cnt_d         <= 4'd0;
        tx_done_d           <= LOW;
        uart_clk_d          <= LOW;

    end else begin
        if (uart_tx_ack_i) begin
            tx_done_d       <= LOW;
        end

        if (uart_delay_d != 16'd0) begin
            uart_delay_d            <= uart_delay_d - 16'd1;
            if (uart_delay_d == half_baud) uart_clk_d <= LOW;
        end else begin
            case (state_d)
                ST_IDLE: begin
                    if (tx_req_i) begin
                        //$display("TX start");
                        state_d         <= ST_SHIFT;
                        reg_shift_d     <= tx_byte_i;
                        busy_d          <= HIGH;
                        uart_tx_pin_d   <= LOW;
                        uart_delay_d    <= baud_div_i;
                        shift_cnt_d     <= 4'd0;
                    end
                end

                ST_SHIFT: begin
                    uart_clk_d          <= HIGH;
                    uart_delay_d        <= baud_div_i;
                    uart_tx_pin_d       <= reg_shift_d[0];
                    reg_shift_d         <= { HIGH, reg_shift_d[7:1] };
                    //$display("TX pin %d", reg_shift_d[0]);

                    if (shift_cnt_d == 4'd8) begin
                        state_d         <= ST_FRAME;
                        uart_tx_pin_d   <= HIGH;
                    end else begin
                        shift_cnt_d     <= shift_cnt_d + 4'd1;
                    end
                end

                ST_FRAME: begin
                    state_d             <= ST_DONE;
                end

                ST_DONE: begin
                    if (~tx_req_i) begin
                        //$display("TX Done");
                        state_d         <= ST_IDLE;
                        tx_done_d       <= HIGH;
                        busy_d          <= LOW;
                    end
                end
            endcase
        end
    end
end

endmodule
