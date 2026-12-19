// Ethernet management and burst SPI slave, mode 0, MSB first.
// Protocol: docs/rp2040-firmware/ethernet.md.
module eth_controller #(
    parameter integer CLOCK_HZ = 50350000,
    parameter integer RESET_CYCLES = CLOCK_HZ / 50,
    parameter integer SETTLE_CYCLES = CLOCK_HZ / 20
)(
    input wire clk, reset_n,
    input wire spi_cs, spi_clk, spi_mosi,
    output wire spi_miso,
    output wire phy_reset_n, mdc,
    inout wire mdio,
    input wire rxclk, rxdv, rxer,
    input wire [3:0] rxd,
    input wire txclk,
    output wire txen,
    output wire [3:0] txd
);
    localparam integer READY_CYCLES = RESET_CYCLES + SETTLE_CYCLES;
    reg [31:0] phy_timer;
    always @(posedge clk or negedge reset_n)
        if (!reset_n) phy_timer <= 0;
        else if (phy_timer < READY_CYCLES) phy_timer <= phy_timer+1'b1;
    assign phy_reset_n = reset_n && phy_timer >= RESET_CYCLES;
    wire phy_ready = phy_timer >= READY_CYCLES;

    reg enable, mdio_start, mdio_read;
    reg [4:0] mdio_reg;
    reg [15:0] mdio_wdata;
    wire [15:0] mdio_rdata;
    wire mdio_busy, mdio_error;
    eth_mdio #(.CLOCK_HZ(CLOCK_HZ)) u_mdio (
        .clk(clk), .reset_n(reset_n), .start(mdio_start), .read_op(mdio_read),
        .reg_addr(mdio_reg), .wdata(mdio_wdata), .rdata(mdio_rdata),
        .busy(mdio_busy), .error(mdio_error), .mdc(mdc), .mdio(mdio)
    );
    wire rx_ready, tx_busy;
    wire [10:0] rx_length;
    wire [7:0] rx_data, rx_bad, rx_full;
    reg [10:0] rx_addr, tx_addr, tx_length, tx_written;
    reg [7:0] tx_data;
    reg rx_pop, tx_write, tx_commit, tx_invalid;
    eth_mii_mac u_mac (
        .clk(clk), .reset_n(reset_n), .enable(enable),
        .rxclk(rxclk), .rxdv(rxdv), .rxer(rxer), .rxd(rxd),
        .txclk(txclk), .txen(txen), .txd(txd),
        .rx_ready(rx_ready), .rx_length(rx_length), .rx_addr(rx_addr),
        .rx_data(rx_data), .rx_pop(rx_pop), .rx_bad(rx_bad), .rx_full(rx_full),
        .tx_write(tx_write), .tx_addr(tx_addr), .tx_data(tx_data),
        .tx_length(tx_length), .tx_commit(tx_commit), .tx_busy(tx_busy)
    );
    function [7:0] read_reg;
        input [5:0] addr;
        begin
            case (addr)
                0: read_reg=8'he1;
                1: read_reg={tx_invalid,1'b0,enable,mdio_error,mdio_busy,tx_busy,rx_ready,phy_ready};
                2: read_reg=rx_ready ? rx_length[7:0] : 8'b0;
                3: read_reg=rx_ready ? {5'b0,rx_length[10:8]} : 8'b0;
                6: read_reg=tx_length[7:0];
                7: read_reg={5'b0,tx_length[10:8]};
                9: read_reg={3'b0,mdio_reg};
                10: read_reg=mdio_wdata[7:0];
                11: read_reg=mdio_wdata[15:8];
                12: read_reg=mdio_rdata[7:0];
                13: read_reg=mdio_rdata[15:8];
                16: read_reg=rx_bad;
                17: read_reg=rx_full;
                default: read_reg=0;
            endcase
        end
    endfunction

    (* altera_attribute = "-name SYNCHRONIZER_IDENTIFICATION FORCED_IF_ASYNCHRONOUS" *)
    reg [1:0] cs_sync, sck_sync, mosi_sync;
    reg sck_prev;
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin cs_sync <= 3; sck_sync <= 0; mosi_sync <= 0; sck_prev <= 0; end
        else begin
            cs_sync <= {cs_sync[0],spi_cs}; sck_sync <= {sck_sync[0],spi_clk};
            mosi_sync <= {mosi_sync[0],spi_mosi}; sck_prev <= sck_sync[1];
        end
    end
    localparam CMD=0, REG_READ=1, REG_WRITE=2, RX_HI=3, RX_LO=4,
               RX_WAIT=5, RX_STREAM=6, TX_HI=7, TX_LO=8, TX_STREAM=9, IGNORE=10;
    reg [3:0] state;
    reg [2:0] bit_count;
    reg [7:0] input_shift, output_shift, response;
    reg [5:0] reg_addr;
    reg [15:0] offset;
    wire [7:0] byte_in = {input_shift[6:0],mosi_sync[1]};
    assign spi_miso = spi_cs ? 1'bz : output_shift[7];
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            state <= CMD; bit_count <= 0; input_shift <= 0; output_shift <= 8'hff;
            response <= 8'hff; reg_addr <= 0; offset <= 0; rx_addr <= 0; rx_pop <= 0;
            tx_addr <= 0; tx_length <= 0; tx_written <= 0; tx_data <= 0;
            tx_write <= 0; tx_commit <= 0; tx_invalid <= 0; enable <= 0;
            mdio_start <= 0; mdio_read <= 0; mdio_reg <= 0; mdio_wdata <= 0;
        end else begin
            rx_pop <= 0; tx_write <= 0; tx_commit <= 0; mdio_start <= 0;
            if (cs_sync[1]) begin
                state <= CMD; bit_count <= 0; input_shift <= 0;
                output_shift <= 8'hff; response <= 8'hff;
            end else if (sck_sync[1] && !sck_prev) begin
                input_shift <= byte_in; bit_count <= bit_count+1'b1;
                if (bit_count == 7) case (state)
                    CMD: begin
                        reg_addr <= byte_in[5:0];
                        if (byte_in == 8'hf0) state <= RX_HI;
                        else if (byte_in == 8'h70) state <= TX_HI;
                        else if (byte_in[7:6] == 2'b10) begin
                            response <= read_reg(byte_in[5:0]); state <= REG_READ;
                        end else if (byte_in[7:6] == 2'b00) state <= REG_WRITE;
                        else state <= IGNORE;
                    end
                    REG_READ: state <= IGNORE;
                    REG_WRITE: begin
                        state <= IGNORE;
                        case (reg_addr)
                            4: if (byte_in == 1) rx_pop <= 1;
                            5: if (byte_in == 1 && phy_ready) enable <= 1;
                               else if (byte_in == 0) enable <= 0;
                            6: if (!tx_busy) tx_length[7:0] <= byte_in;
                            7: if (!tx_busy) tx_length[10:8] <= byte_in[2:0];
                            8: if (!tx_busy) begin
                                if (byte_in == 1) begin tx_written <= 0; tx_invalid <= 0; end
                                else if (byte_in == 2) begin
                                    if (!tx_invalid && enable && tx_written == tx_length &&
                                        tx_length >= 14 && tx_length <= 1514) tx_commit <= 1;
                                    else tx_invalid <= 1;
                                end
                            end
                            9: if (!mdio_busy) mdio_reg <= byte_in[4:0];
                            10: if (!mdio_busy) mdio_wdata[7:0] <= byte_in;
                            11: if (!mdio_busy) mdio_wdata[15:8] <= byte_in;
                            14: if (!mdio_busy && phy_ready && (byte_in == 1 || byte_in == 2)) begin
                                mdio_read <= byte_in == 1; mdio_start <= 1;
                            end
                            default: ;
                        endcase
                    end
                    RX_HI: begin offset[15:8] <= byte_in; state <= RX_LO; end
                    RX_LO: begin offset[7:0] <= byte_in; rx_addr <= {offset[10:8],byte_in}; state <= RX_WAIT; end
                    RX_WAIT, RX_STREAM: begin
                        response <= rx_ready && offset < {5'b0,rx_length} ? rx_data : 8'b0;
                        if (offset != 16'hffff) begin offset <= offset+1'b1; rx_addr <= rx_addr+1'b1; end
                        state <= RX_STREAM;
                    end
                    TX_HI: begin offset[15:8] <= byte_in; state <= TX_LO; end
                    TX_LO: begin offset[7:0] <= byte_in; state <= TX_STREAM; end
                    TX_STREAM: begin
                        if (!tx_busy && !tx_invalid && offset == {5'b0,tx_written} && offset < 1514) begin
                            tx_addr <= offset[10:0]; tx_data <= byte_in; tx_write <= 1;
                            tx_written <= tx_written+1'b1; offset <= offset+1'b1;
                        end else if (!tx_busy) tx_invalid <= 1;
                    end
                    default: ;
                endcase
            end else if (!sck_sync[1] && sck_prev) begin
                if (bit_count == 0) output_shift <= response;
                else output_shift <= {output_shift[6:0],1'b0};
            end
        end
    end
endmodule
