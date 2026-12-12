module uart_block # (
    parameter [3:0]  ADDRESS_MAP    = 4'hA,     // slot 2 default
    parameter [1:0]  OFFSET_MAP     = 2'h0      // offset in the DEVSEL space to allow multiple blocks
)
(
    input           clk_i,
    input           reset_i,

    input  [7:0]    addr_i,
    input  [7:0]    wdata_i,
    output [7:0]    rdata_o,
    input           cs_i,
    input           rw_i,

    output          uart_rx_irq_o,
    output          uart_tx_irq_o,

    output          uart_tx_clock_o,
    output          uart_rx_clock_o,
    input           uart_rx_pin_i,
    output          uart_tx_pin_o    
);

//////////////////////////////////////////////////////////////////////////////////////

`include "uart_types.vh"

//////////////////////////////////////////////////////////////////////////////////////

wire        reg_control_w   = (addr_i[7:0] == { ADDRESS_MAP, OFFSET_MAP, REG_CONTROL });
wire        reg_baud_l_w    = (addr_i[7:0] == { ADDRESS_MAP, OFFSET_MAP, REG_BAUD_L });
wire        reg_baud_h_w    = (addr_i[7:0] == { ADDRESS_MAP, OFFSET_MAP, REG_BAUD_H });
wire        reg_data_w      = (addr_i[7:0] == { ADDRESS_MAP, OFFSET_MAP, REG_DATA });

reg [7:0]   tx_hold_d;
reg         state_bus_d;
reg [7:0]   data_read_d;
reg         tx_req_d;
reg [15:0]  baud_div_d;

reg         ctrl_rx_en_d;
reg         ctrl_tx_en_d;

reg         ctrl_rx_irq_en_d;
reg         ctrl_tx_irq_en_d;

wire        tx_busy_w;
wire        rx_full_w;
wire [7:0]  uart_rx_data_w;

wire        tx_ack_w;
wire        rx_ack_w;
wire        tx_done_w;
wire        bus_access_w   = cs_i & (state_bus_d == ST_BUS_IDLE);

//////////////////////////////////////////////////////////////////////////////////////

assign      rdata_o         = data_read_d;
assign      tx_ack_w        = bus_access_w & ((reg_control_w & rw_i) | (reg_data_w & ~rw_i));
// Consume exactly the byte captured on the accepted DATA read edge.
assign      rx_ack_w        = bus_access_w & reg_data_w & rw_i;

assign      uart_rx_irq_o   = (rx_full_w & ctrl_rx_irq_en_d);
assign      uart_tx_irq_o   = (tx_done_w & ctrl_tx_irq_en_d);

//////////////////////////////////////////////////////////////////////////////////////

uart_tx uart_tx_instance (
    .clk_i          (clk_i),
    .reset_i        (reset_i),

    .tx_req_i       (tx_req_d),
    .tx_byte_i      (tx_hold_d),
    .baud_div_i     (baud_div_d),

    .uart_tx_ack_i  (tx_ack_w),
    .tx_done_o      (tx_done_w),

    .tx_busy_o      (tx_busy_w),
    .uart_clk_o     (uart_tx_clock_o),
    .uart_tx_pin_o  (uart_tx_pin_o)
);

uart_rx uart_rx_instance (
    .clk_i          (clk_i),
    .reset_i        (reset_i),

    .baud_div_i     (baud_div_d),

    .rx_ack_i       (rx_ack_w),
    .rx_full_o      (rx_full_w),
    .rx_byte_o      (uart_rx_data_w),

    .uart_clk_o     (uart_rx_clock_o),
    .uart_rx_pin_i  (uart_rx_pin_i | ~ctrl_rx_en_d)
);

//////////////////////////////////////////////////////////////////////////////////////

always @(posedge clk_i) begin
    if (~reset_i) begin
        state_bus_d         <= ST_BUS_IDLE;
        tx_hold_d           <= 8'd0;
        tx_req_d            <= LOW;
        data_read_d         <= 8'd0;
        baud_div_d          <= 16'd0;
        ctrl_rx_en_d        <= LOW;
        ctrl_tx_en_d        <= LOW;
        ctrl_rx_irq_en_d    <= LOW;
        ctrl_tx_irq_en_d    <= LOW;

    end else begin
        case (state_bus_d)
            ST_BUS_IDLE: begin
                if (cs_i) begin
                    if (~rw_i) begin
                        state_bus_d             <= ST_BUS_BUSY;
                        //$display("write %02x to %02x\n", wdata_i, addr_i);

                        if (reg_data_w) begin
                            tx_hold_d           <= wdata_i[7:0];
                            tx_req_d            <= ctrl_tx_en_d;
                        end else if (reg_baud_l_w) begin
                            baud_div_d[7:0]     <= wdata_i;
                        end else if (reg_baud_h_w) begin
                            baud_div_d[15:8]    <= wdata_i[7:0];
                        end else if (reg_control_w) begin
                            ctrl_tx_en_d        <= wdata_i[5];
                            ctrl_rx_en_d        <= wdata_i[4];
                            ctrl_tx_irq_en_d    <= wdata_i[3];
                            ctrl_rx_irq_en_d    <= wdata_i[2];
                        end
                    
                    end else begin
                        state_bus_d             <= ST_BUS_BUSY;
                        //$display("read %02x\n", addr_i);

                        if (reg_data_w) begin
                            data_read_d         <= uart_rx_data_w;
                        end else if (reg_baud_l_w) begin
                            data_read_d         <= baud_div_d[7:0];
                        end else if (reg_baud_h_w) begin
                            data_read_d         <= baud_div_d[15:8];
                        end else if (reg_control_w) begin
                            data_read_d         <= { ~tx_busy_w, rx_full_w, ctrl_tx_en_d, ctrl_rx_en_d, 
                                                           ctrl_tx_irq_en_d, ctrl_rx_irq_en_d, 2'd0 };
                        end                
                    end
                end
            end

            ST_BUS_BUSY: begin
                if (~cs_i) begin
                    state_bus_d     <= ST_BUS_IDLE;
                    tx_req_d        <= LOW;
                end
            end
        endcase
    end
end

endmodule
