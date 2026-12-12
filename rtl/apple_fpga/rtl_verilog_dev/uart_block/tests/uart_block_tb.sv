`timescale 1ns/1ps
module uart_block_tb;
    localparam [7:0] CONTROL = 8'hA0, BAUD_L = 8'hA1,
                     BAUD_H = 8'hA2, DATA = 8'hA3;

    reg clk = 0, reset_n = 0;
    reg [7:0] addr = 0, wdata = 0;
    reg cs = 0, rw = 1, serial_rx = 1, loopback = 0;
    wire [7:0] rdata;
    wire serial_tx, tx_irq, rx_irq, tx_clock, rx_clock;
    integer bit_cycles = 16;
    integer arrival_cycle, completion_cycle, timeout;
    reg [7:0] value, status, overlap_value;

    uart_block dut (
        .clk_i(clk), .reset_i(reset_n), .addr_i(addr), .wdata_i(wdata),
        .rdata_o(rdata), .cs_i(cs), .rw_i(rw), .uart_rx_irq_o(rx_irq),
        .uart_tx_irq_o(tx_irq), .uart_tx_clock_o(tx_clock),
        .uart_rx_clock_o(rx_clock),
        .uart_rx_pin_i(loopback ? serial_tx : serial_rx), .uart_tx_pin_o(serial_tx)
    );

    task automatic tick;
        #5; clk = 1; #1; #4; clk = 0;
    endtask

    task automatic cycles(input integer count);
        repeat (count) tick();
    endtask

    task automatic reset;
        cs = 0; addr = 0; rw = 1; serial_rx = 1; loopback = 0; reset_n = 0;
        cycles(3);
        if (rdata !== 0 || serial_tx !== 1 || tx_irq !== 0 || rx_irq !== 0 ||
            tx_clock !== 0 || rx_clock !== 0)
            $fatal(1, "Reset must clear data/IRQs/clocks and idle TX high");
        reset_n = 1; tick();
    endtask

    task automatic write_reg(input [7:0] a, input [7:0] v);
        addr = a; wdata = v; rw = 0; cs = 1; tick();
        cs = 0; addr = 8'hFF; tick();
    endtask

    // Every read selects the device for exactly one clock. Change the address
    // immediately after selection to catch late sampling of the bus inputs.
    task automatic read_reg(input [7:0] a, output [7:0] v);
        addr = a; rw = 1; cs = 1; tick(); v = rdata;
        cs = 0; addr = 8'hFF; tick();
    endtask

    task automatic configure(input [15:0] divisor, input [7:0] control);
        write_reg(CONTROL, 0);
        write_reg(BAUD_L, divisor[7:0]);
        write_reg(BAUD_H, divisor[15:8]);
        write_reg(CONTROL, control);
    endtask

    task automatic check_reset_registers;
        read_reg(CONTROL, value);
        if (value !== 8'h80) $fatal(1, "Reset CONTROL=%02x, expected 80", value);
        read_reg(BAUD_L, value);
        if (value !== 0) $fatal(1, "Reset BAUD_L must be zero");
        read_reg(BAUD_H, value);
        if (value !== 0) $fatal(1, "Reset BAUD_H must be zero");
        read_reg(DATA, value);
        if (value !== 0) $fatal(1, "Reset DATA must be zero");
    endtask

    // Measure the public RX IRQ latency on a valid frame, then optionally
    // place a bus read on that same frame cycle to exercise completion races.
    task automatic send_frame(input [7:0] byte_value, input bit valid_stop,
                              input integer read_cycle = 0);
        reg previous_irq;
        previous_irq = rx_irq;
        arrival_cycle = 0;
        for (integer i = 0; i < 10 * bit_cycles; i++) begin
            if (i < bit_cycles) serial_rx = 0;
            else if (i < 9 * bit_cycles) serial_rx = byte_value[i / bit_cycles - 1];
            else serial_rx = valid_stop;
            if (i + 1 == read_cycle) begin
                addr = DATA; rw = 1; cs = 1;
            end
            tick();
            if (rx_irq && !previous_irq && arrival_cycle == 0) arrival_cycle = i + 1;
            previous_irq = rx_irq;
            if (i + 1 == read_cycle) begin
                overlap_value = rdata;
                cs = 0; addr = 8'hFF;
            end
        end
        serial_rx = 1;
    endtask

    task automatic expect_rx(input [7:0] expected);
        read_reg(CONTROL, status);
        if (!status[6] || !rx_irq) $fatal(1, "Expected pending RX byte %02x", expected);
        read_reg(DATA, value);
        if (value !== expected) $fatal(1, "RX=%02x, expected %02x", value, expected);
        if (rx_irq) $fatal(1, "Accepted DATA read must acknowledge RX once");
        read_reg(CONTROL, status);
        if (status[6]) $fatal(1, "RX-full must clear after DATA read");
    endtask

    task automatic check_tx_frame(input [15:0] divisor, input [7:0] byte_value);
        reg expected;
        configure(divisor, 8'h28); // TX and its completion IRQ enabled.
        write_reg(DATA, byte_value);
        for (integer symbol = 0; symbol < 10; symbol++) begin
            if (symbol == 0) expected = 0;
            else if (symbol == 9) expected = 1;
            else expected = byte_value[symbol - 1];
            if (serial_tx !== expected) $fatal(1, "Wrong TX symbol %0d", symbol);
            repeat (int'(divisor)) begin
                tick();
                if (serial_tx !== expected)
                    $fatal(1, "TX bit shorter than divisor+1, divisor=%0d", divisor);
            end
            tick();
        end
        tick();
        if (!tx_irq) $fatal(1, "TX IRQ must latch after the full stop bit");
        read_reg(CONTROL, status);
        if (!status[7] || tx_irq) $fatal(1, "TX must be ready and CONTROL must acknowledge IRQ");
    endtask

    initial begin
        reset(); check_reset_registers();
        configure(16'h1234, 8'h3c);
        reset(); check_reset_registers();
        configure(15, 8'h3c);
        send_frame(8'ha5, 1);
        if (!rx_irq) $fatal(1, "Warm reset setup requires pending RX");
        write_reg(DATA, 8'hff); cycles(16);
        if (!tx_clock) $fatal(1, "Warm reset setup requires high TX timing output");
        reset(); check_reset_registers();
        $display("PASS cold and in-flight warm reset clear configuration, buffers, IRQs and clocks");

        configure(15, 8'h3c);
        send_frame(8'ha5, 1);
        completion_cycle = arrival_cycle;
        expect_rx(8'ha5);
        $display("PASS one-clock DATA reads capture and acknowledge the received byte");

        send_frame(8'ha5, 0); cycles(bit_cycles);
        if (rx_irq) $fatal(1, "Low stop bit must not publish a byte");
        read_reg(CONTROL, status);
        if (status[6]) $fatal(1, "Framing error must not set RX-full");
        serial_rx = 0; cycles(40 * bit_cycles);
        if (rx_irq) $fatal(1, "A sustained break must not generate RX bytes");
        serial_rx = 1; cycles(bit_cycles);
        send_frame(8'h6b, 1); expect_rx(8'h6b);
        $display("PASS invalid stop bits and breaks are rejected; valid reception recovers");

        send_frame(8'ha5, 1);
        send_frame(8'h3c, 1);
        expect_rx(8'ha5);
        send_frame(8'h3c, 1); expect_rx(8'h3c);
        $display("PASS unread RX byte is preserved when another frame arrives");

        send_frame(8'ha5, 1);
        addr = DATA; rw = 1; cs = 1; tick();
        if (rdata !== 8'ha5 || rx_irq) $fatal(1, "Held DATA read initial snapshot/ACK failed");
        send_frame(8'h3c, 1);
        if (rdata !== 8'ha5 || !rx_irq)
            $fatal(1, "Held DATA read must retain its snapshot and preserve a later byte");
        cs = 0; addr = 8'hFF; tick();
        expect_rx(8'h3c);
        $display("PASS held DATA read acknowledges once and does not consume later arrivals");

        if (completion_cycle == 0) $fatal(1, "No RX completion cycle measured");
        send_frame(8'ha5, 1);
        send_frame(8'h3c, 1, completion_cycle);
        if (overlap_value !== 8'ha5) $fatal(1, "Simultaneous read must return the old byte");
        expect_rx(8'h3c);
        send_frame(8'h6d, 1, completion_cycle);
        expect_rx(8'h6d);
        $display("PASS simultaneous RX completion and full/empty DATA reads preserve the new byte");

        // A pulse shorter than half a bit must not become a frame. Move the
        // input between clock edges to exercise asynchronous input phases.
        #2; serial_rx = 0; cycles(2); serial_rx = 1;
        cycles(12 * bit_cycles);
        if (rx_irq) $fatal(1, "False start must not publish a byte");
        #3; send_frame(8'h96, 1); expect_rx(8'h96);
        $display("PASS short false start is rejected and asynchronous RX phase is tolerated");

        check_tx_frame(15, 8'h55);
        check_tx_frame(16, 8'haa);
        check_tx_frame(433, 8'hff);
        $display("PASS full 8N1 TX bit timing at odd/even divisors and documented 115200 setting");

        configure(15, 8'h28);
        write_reg(DATA, 8'ha5);
        addr = CONTROL; rw = 1; cs = 1; tick();
        cycles(180);
        if (!tx_irq) $fatal(1, "Held CONTROL read must not acknowledge a later TX completion");
        cs = 0; tick();
        read_reg(CONTROL, status);
        if (!status[7] || tx_irq) $fatal(1, "Next CONTROL read must acknowledge TX completion");
        $display("PASS TX completion is latched and acknowledged once per bus access");

        // Exercise every data pattern, including zero, high-bit bytes and FF.
        for (integer rate = 0; rate < 3; rate++) begin
            if (rate == 0) bit_cycles = 16;
            else if (rate == 1) bit_cycles = 17;
            else bit_cycles = 434;
            configure(16'(bit_cycles - 1), 8'h3c);
            loopback = 1;
            for (integer b = 0; b < 256; b++) begin
                write_reg(DATA, 8'(b));
                timeout = 0;
                while (!rx_irq && timeout < 12 * bit_cycles) begin tick(); timeout++; end
                if (!rx_irq) $fatal(1, "Loopback timed out at divisor %0d byte %02x", bit_cycles-1, b);
                expect_rx(8'(b));
                read_reg(CONTROL, status);
                timeout = 0;
                while (!status[7] && timeout < 2 * bit_cycles) begin
                    read_reg(CONTROL, status); timeout++;
                end
                if (!status[7]) $fatal(1, "TX did not become ready after loopback");
            end
        end
        $display("PASS all 256 bytes loop back at divisors 15, 16 and 433");
        $finish;
    end

    initial begin
        #20000000;
        $fatal(1, "UART regression watchdog expired");
    end
endmodule
