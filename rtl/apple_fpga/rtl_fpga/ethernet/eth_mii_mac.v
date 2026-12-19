// 10/100 full-duplex MII. Frame buffers use independent-clock RAM ports.
// Ownership changes only after all bytes and length are stable; neither
// clock domain writes a bank owned by the other. No Apple SDRAM access.
module eth_mii_mac (
    input wire clk, reset_n, enable,
    input wire rxclk, rxdv, rxer,
    input wire [3:0] rxd,
    input wire txclk,
    output reg txen,
    output reg [3:0] txd,
    output wire rx_ready,
    output wire [10:0] rx_length,
    input wire [10:0] rx_addr,
    output reg [7:0] rx_data,
    input wire rx_pop,
    output wire [7:0] rx_bad, rx_full,
    input wire tx_write,
    input wire [10:0] tx_addr,
    input wire [7:0] tx_data,
    input wire [10:0] tx_length,
    input wire tx_commit,
    output wire tx_busy
);
    // Four reflected CRC bits per MII clock, low nibble first.
    // Linear transform: no serial chain of eight polynomial steps.
    function [31:0] crc_nibble;
        input [31:0] crc;
        input [3:0] data;
        reg [3:0] mix;
        begin
            mix = crc[3:0] ^ data;
            crc_nibble = {4'b0,crc[31:4]}
                ^ (mix[0] ? 32'h1db71064 : 32'b0)
                ^ (mix[1] ? 32'h3b6e20c8 : 32'b0)
                ^ (mix[2] ? 32'h76dc4190 : 32'b0)
                ^ (mix[3] ? 32'hedb88320 : 32'b0);
        end
    endfunction
    function [7:0] ungray;
        input [7:0] g;
        integer i;
        begin
            ungray[7] = g[7];
            for (i=6; i>=0; i=i-1) ungray[i] = ungray[i+1] ^ g[i];
        end
    endfunction

    (* altera_attribute = "-name SYNCHRONIZER_IDENTIFICATION FORCED_IF_ASYNCHRONOUS" *)
    reg [1:0] rx_reset, tx_reset;
    always @(posedge rxclk or negedge reset_n)
        if (!reset_n) rx_reset <= 0; else rx_reset <= {rx_reset[0],1'b1};
    always @(posedge txclk or negedge reset_n)
        if (!reset_n) tx_reset <= 0; else tx_reset <= {tx_reset[0],1'b1};
    wire rx_rst_n = rx_reset[1], tx_rst_n = tx_reset[1];

    reg [7:0] rx_mem [0:4095];
    reg [7:0] tx_mem [0:2047];
    reg [1:0] rx_done, rx_ack;
    reg rx_wr_bank, rx_rd_bank;
    reg [10:0] rx_len0, rx_len1;
    reg [7:0] bad_count, full_count, bad_gray, full_gray;
    (* altera_attribute = "-name SYNCHRONIZER_IDENTIFICATION FORCED_IF_ASYNCHRONOUS" *)
    reg [1:0] rx_ack_meta, rx_ack_sync, rx_enable;
    (* altera_attribute = "-name SYNCHRONIZER_IDENTIFICATION FORCED_IF_ASYNCHRONOUS" *)
    reg [1:0] rx_done_meta, rx_done_sync, rx_done_stable;
    reg [10:0] len0_meta, len0_sync, len1_meta, len1_sync;
    reg [7:0] bad_meta, bad_sync, full_meta, full_sync;
    assign rx_bad = ungray(bad_sync);
    assign rx_full = ungray(full_sync);
    assign rx_ready = rx_done_stable[rx_rd_bank] != rx_ack[rx_rd_bank];
    assign rx_length = rx_rd_bank ? len1_sync : len0_sync;
    always @(posedge clk) rx_data <= rx_mem[{rx_rd_bank,rx_addr}];

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            rx_ack <= 0; rx_rd_bank <= 0; rx_done_meta <= 0; rx_done_sync <= 0; rx_done_stable <= 0;
            len0_meta <= 0; len0_sync <= 0; len1_meta <= 0; len1_sync <= 0;
            bad_meta <= 0; bad_sync <= 0; full_meta <= 0; full_sync <= 0;
        end else begin
            rx_done_meta <= rx_done; rx_done_sync <= rx_done_meta; rx_done_stable <= rx_done_sync;
            len0_meta <= rx_len0; len0_sync <= len0_meta;
            len1_meta <= rx_len1; len1_sync <= len1_meta;
            bad_meta <= bad_gray; bad_sync <= bad_meta;
            full_meta <= full_gray; full_sync <= full_meta;
            if (rx_pop && rx_ready) begin
                rx_ack[rx_rd_bank] <= rx_done_stable[rx_rd_bank];
                rx_rd_bank <= ~rx_rd_bank;
            end
        end
    end
    always @(posedge rxclk or negedge rx_rst_n) begin
        if (!rx_rst_n) begin rx_ack_meta <= 0; rx_ack_sync <= 0; rx_enable <= 0; end
        else begin
            rx_ack_meta <= rx_ack; rx_ack_sync <= rx_ack_meta;
            rx_enable <= {rx_enable[0],enable};
        end
    end
    localparam RX_IDLE=0, RX_PREAMBLE=1, RX_BODY=2, RX_DROP=3;
    reg [1:0] rs;
    reg half_byte, invalid, saw_preamble;
    reg [3:0] low_nibble;
    reg [10:0] count;
    reg [31:0] rx_crc;
    // Capture the PHY pins before the frame decoder. This confines the
    // external input path to a single I/O register, not CRC/control logic.
    reg [3:0] rxd_q;
    reg rxdv_q, rxer_q;
    always @(posedge rxclk or negedge rx_rst_n) begin
        if (!rx_rst_n) begin rxd_q <= 0; rxdv_q <= 0; rxer_q <= 0; end
        else begin rxd_q <= rxd; rxdv_q <= rxdv; rxer_q <= rxer; end
    end
    wire [7:0] rx_byte = {rxd_q,low_nibble};
    wire bank_free = rx_done[rx_wr_bank] == rx_ack_sync[rx_wr_bank];
    wire rx_store = rs == RX_BODY && rxdv_q && half_byte && count < 1518;
    always @(posedge rxclk)
        if (rx_store) rx_mem[{rx_wr_bank,count}] <= rx_byte;
    always @(posedge rxclk or negedge rx_rst_n) begin
        if (!rx_rst_n) begin
            rs <= RX_IDLE; half_byte <= 0; invalid <= 0; saw_preamble <= 0;
            low_nibble <= 0; count <= 0; rx_crc <= 32'hffffffff;
            rx_done <= 0; rx_wr_bank <= 0; rx_len0 <= 0; rx_len1 <= 0;
            bad_count <= 0; full_count <= 0; bad_gray <= 0; full_gray <= 0;
        end else begin
            // Registered Gray encoding permits observation across domains.
            bad_gray <= bad_count ^ (bad_count >> 1);
            full_gray <= full_count ^ (full_count >> 1);
            case (rs)
                RX_IDLE: if (rxdv_q) begin
                    if (!rx_enable[1]) rs <= RX_DROP;
                    else if (!bank_free) begin
                        full_count <= full_count + 1'b1; rs <= RX_DROP;
                    end else begin
                        rs <= RX_PREAMBLE; half_byte <= 1; low_nibble <= rxd_q;
                        invalid <= rxer_q; saw_preamble <= 0;
                    end
                end
                RX_PREAMBLE: if (!rxdv_q) begin
                    bad_count <= bad_count+1'b1; rs <= RX_IDLE;
                end else begin
                    invalid <= invalid | rxer_q;
                    half_byte <= ~half_byte;
                    if (!half_byte) low_nibble <= rxd_q;
                    else if (rx_byte == 8'h55) saw_preamble <= 1;
                    else if (rx_byte == 8'hd5 && saw_preamble) begin
                        rs <= RX_BODY; count <= 0; rx_crc <= 32'hffffffff;
                    end else begin bad_count <= bad_count+1'b1; rs <= RX_DROP; end
                end
                RX_BODY: if (!rxdv_q) begin
                    if (!half_byte && !invalid && rx_enable[1] &&
                        count >= 64 && rx_crc == 32'hdebb20e3) begin
                        if (rx_wr_bank) rx_len1 <= count-11'd4;
                        else rx_len0 <= count-11'd4;
                        rx_done[rx_wr_bank] <= ~rx_done[rx_wr_bank];
                        rx_wr_bank <= ~rx_wr_bank;
                    end else bad_count <= bad_count+1'b1;
                    rs <= RX_IDLE;
                end else begin
                    invalid <= invalid | rxer_q | !rx_enable[1];
                    half_byte <= ~half_byte;
                    if (count < 1518) begin
                        rx_crc <= crc_nibble(rx_crc,rxd_q);
                        if (!half_byte) low_nibble <= rxd_q;
                        else count <= count+1'b1;
                    end else invalid <= 1;
                end
                RX_DROP: if (!rxdv_q) rs <= RX_IDLE;
            endcase
        end
    end

    reg tx_req, tx_ack;
    reg [10:0] tx_len_hold;
    (* altera_attribute = "-name SYNCHRONIZER_IDENTIFICATION FORCED_IF_ASYNCHRONOUS" *)
    reg [1:0] tx_ack_sync, tx_req_sync, tx_enable;
    reg tx_req_stable;
    reg [10:0] tx_len_meta, tx_len_sync;
    assign tx_busy = tx_req != tx_ack_sync[1];
    always @(posedge clk) if (tx_write && !tx_busy) tx_mem[tx_addr] <= tx_data;
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin tx_req <= 0; tx_len_hold <= 0; tx_ack_sync <= 0; end
        else begin
            tx_ack_sync <= {tx_ack_sync[0],tx_ack};
            if (tx_commit && !tx_busy && enable && tx_length >= 14 && tx_length <= 1514) begin
                tx_len_hold <= tx_length; tx_req <= ~tx_req;
            end
        end
    end
    always @(posedge txclk or negedge tx_rst_n) begin
        if (!tx_rst_n) begin tx_req_sync <= 0; tx_req_stable <= 0; tx_enable <= 0; tx_len_meta <= 0; tx_len_sync <= 0; end
        else begin
            tx_req_sync <= {tx_req_sync[0],tx_req}; tx_req_stable <= tx_req_sync[1]; tx_enable <= {tx_enable[0],enable};
            tx_len_meta <= tx_len_hold; tx_len_sync <= tx_len_meta;
        end
    end

    localparam TX_IDLE=0, TX_PRE=1, TX_LOW=2, TX_HIGH=3, TX_FCS=4, TX_GAP=5;
    reg [2:0] ts;
    reg [4:0] nib_count;
    reg [10:0] tx_index, tx_rd_addr;
    reg [7:0] tx_ram_data, tx_byte;
    reg [31:0] tx_crc, fcs;
    wire [7:0] next_byte = tx_index < tx_len_sync ? tx_ram_data : 8'b0;
    wire [10:0] padded_len = tx_len_sync < 60 ? 11'd60 : tx_len_sync;
    always @(posedge txclk) tx_ram_data <= tx_mem[tx_rd_addr];
    // PHY provides TXCLK. Launch on rising TXCLK for PHY capture on the
    // following rising edge, bounded by the PHY clock-to-data window.
    always @(posedge txclk or negedge tx_rst_n) begin
        if (!tx_rst_n) begin
            ts <= TX_IDLE; txen <= 0; txd <= 0; tx_ack <= 0;
            nib_count <= 0; tx_index <= 0; tx_rd_addr <= 0;
            tx_byte <= 0; tx_crc <= 32'hffffffff; fcs <= 0;
        end else if (!tx_enable[1]) begin
            ts <= TX_IDLE; txen <= 0; txd <= 0; tx_ack <= tx_req_stable;
        end else case (ts)
            TX_IDLE: begin
                txen <= 0; txd <= 0; tx_rd_addr <= 0;
                if (tx_req_stable != tx_ack) begin
                    ts <= TX_PRE; nib_count <= 0; tx_index <= 0; tx_crc <= 32'hffffffff;
                end
            end
            TX_PRE: begin
                txen <= 1; txd <= nib_count == 15 ? 4'hd : 4'h5;
                if (nib_count == 15) ts <= TX_LOW;
                else nib_count <= nib_count+1'b1;
            end
            TX_LOW: begin
                txd <= next_byte[3:0]; tx_byte <= next_byte;
                tx_crc <= crc_nibble(tx_crc,next_byte[3:0]);
                tx_rd_addr <= tx_index+1'b1; ts <= TX_HIGH;
            end
            TX_HIGH: begin
                txd <= tx_byte[7:4]; tx_crc <= crc_nibble(tx_crc,tx_byte[7:4]);
                if (tx_index+1'b1 == padded_len) begin
                    fcs <= ~crc_nibble(tx_crc,tx_byte[7:4]); nib_count <= 0; ts <= TX_FCS;
                end else begin tx_index <= tx_index+1'b1; ts <= TX_LOW; end
            end
            TX_FCS: begin
                txd <= fcs[3:0]; fcs <= {4'b0,fcs[31:4]};
                if (nib_count == 7) begin ts <= TX_GAP; nib_count <= 0; end
                else nib_count <= nib_count+1'b1;
            end
            TX_GAP: begin
                txen <= 0; txd <= 0;
                if (nib_count == 23) begin ts <= TX_IDLE; tx_ack <= tx_req_stable; end
                else nib_count <= nib_count+1'b1;
            end
            default: ts <= TX_IDLE;
        endcase
    end
endmodule
