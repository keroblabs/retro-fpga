`timescale 1ns/1ps
module ethernet_tb;
    reg clk=0, rxclk=0, txclk=0, reset_n=0;
    always #10 clk=~clk;
    always #20 rxclk=~rxclk;
    initial begin #7; forever #20 txclk=~txclk; end
    reg cs=1, sck=0, mosi=0, rxdv=0, rxer=0;
    reg [3:0] rxd=0;
    wire miso, phy_reset_n, mdc, txen;
    wire [3:0] txd;
    tri1 mdio;
    eth_controller #(.CLOCK_HZ(50000000),.RESET_CYCLES(4),.SETTLE_CYCLES(4)) dut (
        .clk(clk),.reset_n(reset_n),.spi_cs(cs),.spi_clk(sck),.spi_mosi(mosi),
        .spi_miso(miso),.phy_reset_n(phy_reset_n),.mdc(mdc),.mdio(mdio),
        .rxclk(rxclk),.rxdv(rxdv),.rxer(rxer),.rxd(rxd),
        .txclk(txclk),.txen(txen),.txd(txd)
    );

    // Independent PHY model: samples incoming MDC edges, supplies TA/data.
    integer mdio_bit=0;
    reg [63:0] mdio_packet=0, mdio_last=0;
    reg mdio_drive=0, mdio_value=1, phy_answers=1;
    reg [15:0] phy_reply=16'hc915;
    assign mdio=mdio_drive ? mdio_value : 1'bz;
    always @(posedge mdc) begin
        mdio_packet={mdio_packet[62:0],mdio};
        mdio_bit=mdio_bit+1;
        if (mdio_bit==64) mdio_last=mdio_packet;
    end
    always @(negedge mdc) begin
        if (mdio_bit==64) begin mdio_bit=0; mdio_drive=0; end
        else if (phy_answers && mdio_bit>=47) begin
            // Captured op bits at absolute positions 34 and 35, stored in
            // a shifting packet. 32 preamble + ST + OP = 36 bits.
            if (((mdio_packet >> (mdio_bit-36)) & 3)==2) begin
                if (mdio_bit==47) begin mdio_drive=1; mdio_value=0; end
                else if (mdio_bit>=48) begin mdio_drive=1; mdio_value=phy_reply[63-mdio_bit]; end
            end
        end
    end

    task automatic start_spi; begin cs=0; #1000; end endtask
    task automatic end_spi; begin #1000; cs=1; #1000; end endtask
    task automatic byte_spi(input [7:0] val, output reg [7:0] got);
        integer i;
        begin
            for(i=7;i>=0;i=i-1) begin
                mosi=val[i]; #125; sck=1; got[i]=miso; #125; sck=0;
            end
        end
    endtask
    task automatic wr(input [7:0] addr,input [7:0] val);
        reg [7:0] dummy;
        begin start_spi(); byte_spi(addr,dummy); byte_spi(val,dummy); end_spi(); end
    endtask
    task automatic rd(input [7:0] addr,output reg [7:0] val);
        reg [7:0] dummy;
        begin start_spi(); byte_spi(addr|8'h80,dummy); byte_spi(0,val); end_spi(); end
    endtask
    task automatic check_reg(input [7:0] addr,input [7:0] val);
        reg [7:0] got;
        begin rd(addr,got); if(got!==val) $fatal(1,"reg %h expected %h got %h",addr,val,got); end
    endtask
    task automatic rx_byte(input [7:0] val,input bit err);
        begin @(negedge rxclk); rxdv=1; rxer=err; rxd=val[3:0];
              @(negedge rxclk); rxd=val[7:4]; end
    endtask
    task automatic rx_frame(input bit corrupt,input bit err);
        integer i;
        begin
            for(i=0;i<7;i=i+1) rx_byte(8'h55,0);
            rx_byte(8'hd5,0);
            for(i=0;i<60;i=i+1) rx_byte(i[7:0],err && i==25);
            // zlib.crc32(bytes(range(60))) = b0ec7fee (little-endian FCS)
            rx_byte(corrupt ? 8'hef : 8'hee,0); rx_byte(8'h7f,0);
            rx_byte(8'hec,0); rx_byte(8'hb0,0);
            @(negedge rxclk); rxdv=0; rxer=0; rxd=0;
            repeat(30) @(negedge rxclk);
        end
    endtask
    task automatic read_frame(input integer start,input integer len);
        integer i; reg [7:0] dummy, got;
        begin
            start_spi(); byte_spi(8'hf0,dummy); byte_spi(start>>8,dummy);
            byte_spi(start,dummy); byte_spi(0,dummy);
            for(i=start;i<start+len;i=i+1) begin
                byte_spi(0,got);
                if(got!==i[7:0]) $fatal(1,"RX byte %0d got %h",i,got);
            end
            end_spi();
        end
    endtask

    reg [7:0] captured[0:71], rx;
    reg [3:0] tx_low;
    integer tx_nibbles=0, tx_packets=0;
    always @(posedge txclk) begin
        if (txen) begin
            if (tx_nibbles%2==0) tx_low=txd;
            else captured[tx_nibbles/2]={txd,tx_low};
            tx_nibbles=tx_nibbles+1;
        end else if(tx_nibbles!=0) begin
            if(tx_nibbles!=144) $fatal(1,"TX wire length %0d",tx_nibbles);
            tx_packets=tx_packets+1; tx_nibbles=0;
        end
    end
    // Compare all basis bits of the linear CRC transform plus a known
    // sequence using the original serial polynomial, independent of masks.
    function automatic [31:0] serial_crc4(input [31:0] crc,input [3:0] data);
        reg [31:0] c;
        integer bit_number;
        begin
            c=crc^{28'b0,data};
            for(bit_number=0;bit_number<4;bit_number=bit_number+1)
                c=(c>>1)^(c[0]?32'hedb88320:32'b0);
            serial_crc4=c;
        end
    endfunction
    integer i;
    initial begin
        for(i=0;i<32;i=i+1)
            if(dut.u_mac.crc_nibble(32'b1<<i,4'b0)!==serial_crc4(32'b1<<i,4'b0))
                $fatal(1,"CRC state bit %0d",i);
        for(i=0;i<16;i=i+1)
            if(dut.u_mac.crc_nibble(32'hffffffff,i[3:0])!==serial_crc4(32'hffffffff,i[3:0]))
                $fatal(1,"CRC data nibble %0d",i);
        #1; reset_n=1; #2; reset_n=0; #200; reset_n=1;
        #3000;
        if(!phy_reset_n) $fatal(1,"PHY reset");
        check_reg(0,8'he1); check_reg(1,1);
        wr(9,3); wr(14,1); #100000;
        check_reg(12,8'h15); check_reg(13,8'hc9);
        if(mdio_last[31:18]!==14'b01100000100011) $fatal(1,"read MDIO header %h",mdio_last);
        phy_answers=0;
        wr(14,1); #100000; check_reg(1,8'h11);
        phy_answers=1;
        wr(9,4); wr(10,8'h41); wr(11,1); wr(14,2); #100000;
        if(mdio_last!==64'hffffffff50920141) $fatal(1,"MDIO write %h",mdio_last);
        check_reg(1,1);
        wr(5,1); #1000; check_reg(1,8'h21);

        rx_frame(0,0); rx_frame(0,0); rx_frame(0,0);
        check_reg(17,1); check_reg(2,60); check_reg(3,0);
        read_frame(0,13); read_frame(13,47);
        wr(4,1); check_reg(2,60); read_frame(0,60);
        wr(4,1); check_reg(1,8'h21);
        rx_frame(1,0); rx_frame(0,1);
        check_reg(16,2); check_reg(1,8'h21);

        // Invalid offset must not publish a frame.
        wr(8,1); wr(6,14); wr(7,0);
        start_spi(); byte_spi(8'h70,rx); byte_spi(0,rx); byte_spi(1,rx);
        byte_spi(0,rx); end_spi(); wr(8,2); check_reg(1,8'ha1);
        wr(8,1);
        start_spi(); byte_spi(8'h70,rx); byte_spi(0,rx); byte_spi(0,rx);
        for(i=0;i<7;i=i+1) byte_spi(i[7:0],rx);
        end_spi();
        start_spi(); byte_spi(8'h70,rx); byte_spi(0,rx); byte_spi(7,rx);
        for(i=7;i<14;i=i+1) byte_spi(i[7:0],rx);
        end_spi(); wr(8,2);
        #20000;
        if(tx_packets!=1) $fatal(1,"TX packet count %0d",tx_packets);
        for(i=0;i<7;i=i+1) if(captured[i]!==8'h55) $fatal(1,"preamble");
        if(captured[7]!==8'hd5) $fatal(1,"SFD");
        for(i=0;i<60;i=i+1)
            if(captured[8+i] !== (i<14 ? i[7:0] : 8'b0)) $fatal(1,"TX byte %0d",i);
        if({captured[71],captured[70],captured[69],captured[68]}!==32'h9614fae5)
            $fatal(1,"TX FCS %h",{captured[71],captured[70],captured[69],captured[68]});
        check_reg(1,8'h21);
        $display("PASS Ethernet MDIO, SPI bursts, RX ownership/error/drop, TX padding/FCS");
        $finish;
    end
    initial begin #10000000; $fatal(1,"timeout"); end
endmodule
