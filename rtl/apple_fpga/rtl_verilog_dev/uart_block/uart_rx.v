module uart_rx (
    input           clk_i,
    input           reset_i,

    input [15:0]    baud_div_i,

    input           rx_ack_i,
    output          rx_full_o,
    output [7:0]    rx_byte_o,
    output          uart_clk_o,

    input           uart_rx_pin_i
);

//////////////////////////////////////////////////////////////////////////////////////

`include "uart_types.vh"

//////////////////////////////////////////////////////////////////////////////////////

reg [15:0]  uart_delay_d;
reg [1:0]   state_d;
reg [7:0]   reg_shift_d;
reg [7:0]   reg_rx_d;
reg         full_d;
reg [2:0]   shift_cnt_d;
reg         uart_clk_d;
(* ASYNC_REG = "TRUE" *) reg rx_meta_d;
(* ASYNC_REG = "TRUE" *) reg rx_sync_d;
reg         rx_prev_d;

wire [15:0] half_baud;

//////////////////////////////////////////////////////////////////////////////////////

assign      half_baud       = {LOW, baud_div_i[15:1]};
assign      uart_clk_o      = uart_clk_d;
assign      rx_full_o       = full_d;
assign      rx_byte_o       = reg_rx_d;

//////////////////////////////////////////////////////////////////////////////////////

// Only the first stage samples the asynchronous pin. All receive logic uses
// the second stage; the previous sample detects a fresh start after a break.
always @(posedge clk_i) begin
    if (~reset_i) begin
        rx_meta_d           <= HIGH;
        rx_sync_d           <= HIGH;
        rx_prev_d           <= HIGH;
    end else begin
        rx_meta_d           <= uart_rx_pin_i;
        rx_sync_d           <= rx_meta_d;
        rx_prev_d           <= rx_sync_d;
    end
end

always @(posedge clk_i) begin
    if (~reset_i) begin
        uart_delay_d        <= 16'd0;
        state_d             <= ST_IDLE;
        reg_shift_d         <= 8'd0;
        full_d              <= LOW;
        shift_cnt_d         <= 3'd0;
        reg_rx_d            <= 8'd0;
        uart_clk_d          <= LOW;
    end else begin
        if (rx_ack_i) begin
            full_d          <= LOW;
        end

        if (uart_delay_d != 16'd0) begin
            uart_delay_d                <= uart_delay_d - 16'd1;
            if (uart_delay_d == half_baud) uart_clk_d <= LOW;
        end else begin
            case (state_d)
                ST_IDLE: begin
                    if (rx_prev_d & ~rx_sync_d) begin
                        uart_delay_d    <= half_baud;
                        state_d         <= ST_FRAME;
                        //uart_clk_d      <= HIGH;
                    end
                end

                ST_FRAME:  begin
                    if (~rx_sync_d) begin
                        uart_delay_d    <= baud_div_i;
                        state_d         <= ST_SHIFT;
                        uart_clk_d      <= HIGH;
                    end else begin
                        state_d         <= ST_IDLE;
                    end
                end

                ST_SHIFT: begin
                    uart_delay_d        <= baud_div_i;
                    uart_clk_d          <= HIGH;
                    reg_shift_d         <= { rx_sync_d, reg_shift_d[7:1] };

                    if (shift_cnt_d == 3'd7) begin
                        state_d         <= ST_DONE;
                    end else begin
                        shift_cnt_d     <= shift_cnt_d + 3'd1;
                    end
                end

                ST_DONE: begin
                    //$display("RX byte 0x%02x", reg_shift_d);
                    shift_cnt_d         <= 3'd0;
                    state_d             <= ST_IDLE;
                    // Reject framing errors and preserve an unread byte. A
                    // simultaneous ACK consumes the old byte and frees room
                    // for this one, so the new full indication takes priority.
                    if (rx_sync_d && (!full_d || rx_ack_i)) begin
                        reg_rx_d        <= reg_shift_d;
                        full_d          <= HIGH;
                    end
                end
            endcase
        end        
    end
end

endmodule
