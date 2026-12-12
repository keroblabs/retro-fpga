`timescale 1ns/1ps
// Behavioral card exercising the physical SPI wires, not DUT state signals.
// It models a single logical sector and checks every command/data CRC.
module sd_spi_card_model (
    input wire reset_n,
    input wire cs,
    input wire sclk,
    input wire mosi,
    output reg miso = 1,
    input bit legacy,
    input bit high_capacity,
    input integer fault,
    input integer r1_delay,
    input integer token_delay,
    output integer commands_seen = 0,
    output reg [5:0] last_opcode = 0,
    output reg [31:0] last_argument = 0
);
    // Faults: 1=no R1, 2=no read token, 3=bad read CRC, 4=read error token,
    // 5=write CRC rejection, 6=write rejection, 7=permanent write busy,
    // 8=R1 address error, 9=never ready for command, 10=CMD13 status error,
    // 11=no write response, 12=invalid write response, 13=no write busy.
    reg [7:0] storage [0:511];
    reg [7:0] incoming [0:511];
    reg initialized = 0;
    reg app_pending = 0;
    integer init_attempts = 0;
    bit aborted;

    function automatic [7:0] command_crc(input [39:0] message);
        reg [46:0] remainder;
        remainder = {message, 7'd0};
        for (int index = 46; index >= 7; index--)
            if (remainder[index]) remainder ^= 47'h89 << (index - 7);
        return {remainder[6:0], 1'b1};
    endfunction

    function automatic [15:0] data_crc(input [15:0] crc, input [7:0] value);
        reg [23:0] remainder;
        // Divide the prior CRC followed by the new byte by x^16+x^12+x^5+1.
        remainder = {crc ^ {value, 8'h00}, 8'h00};
        for (int index = 23; index >= 16; index--)
            if (remainder[index]) remainder ^= 24'h11021 << (index - 16);
        return remainder[15:0];
    endfunction

    task automatic exchange(input [7:0] tx, output reg [7:0] rx);
        rx = 0;
        for (int index = 7; index >= 0; index--) begin
            miso = tx[index];
            @(posedge sclk or posedge cs or negedge reset_n);
            if (cs || !reset_n) begin aborted = 1; miso = 1; return; end
            rx[index] = mosi;
            @(negedge sclk or posedge cs or negedge reset_n);
            if (cs || !reset_n) begin aborted = 1; miso = 1; return; end
        end
    endtask

    task automatic send_byte(input [7:0] value);
        reg [7:0] host_byte;
        if (aborted) return;
        exchange(value, host_byte);
        if (!aborted && host_byte !== 8'hFF)
            $fatal(1, "Host MOSI must remain high while receiving: %h", host_byte);
    endtask

    task automatic send_r1(input [7:0] value);
        repeat (r1_delay) send_byte(8'hFF);
        send_byte(value);
    endtask

    task automatic forever_byte(input [7:0] value);
        while (!aborted) send_byte(value);
    endtask

    task automatic serve_command;
        reg [7:0] packet [0:5];
        reg [7:0] host_byte;
        reg [15:0] crc, received_crc;
        reg [5:0] op;
        reg [31:0] argument;
        bit was_app;
        integer active_fault;
        active_fault = fault;
        if (active_fault == 9) begin forever_byte(0); return; end
        host_byte = 8'hFF;
        while (!aborted && host_byte[7:6] != 2'b01) exchange(8'hFF, host_byte);
        if (aborted) return;
        packet[0] = host_byte;
        for (int index = 1; index < 6; index++) begin
            exchange(8'hFF, packet[index]);
            if (aborted) return;
        end
        op = packet[0][5:0];
        argument = {packet[1], packet[2], packet[3], packet[4]};
        if (packet[5] !== command_crc({packet[0], argument}))
            $fatal(1, "CMD%0d CRC: got %h", op, packet[5]);
        last_opcode = op;
        last_argument = argument;
        commands_seen++;
        was_app = app_pending;
        app_pending = op == 55;
        if (active_fault == 1) begin forever_byte(8'hFF); return; end
        if (active_fault == 8) begin send_r1(8'h20); return; end
        case (op)
            0: begin
                initialized = 0; init_attempts = 0;
                send_r1(8'h01);
            end
            8: begin
                if (legacy) send_r1(8'h05);
                else begin
                    if (argument !== 32'h1AA) $fatal(1, "CMD8 argument");
                    send_r1(8'h01);
                    send_byte(0); send_byte(0); send_byte(1); send_byte(8'hAA);
                end
            end
            55: send_r1(initialized ? 8'h00 : 8'h01);
            41: begin
                if (!was_app) $fatal(1, "ACMD41 missing CMD55 prefix");
                if (argument !== (legacy ? 32'd0 : 32'h40000000))
                    $fatal(1, "ACMD41 HCS argument");
                init_attempts++;
                if (init_attempts >= 3) initialized = 1;
                send_r1(initialized ? 8'h00 : 8'h01);
            end
            58: begin
                send_r1(initialized ? 8'h00 : 8'h01);
                send_byte({initialized, (initialized && high_capacity), 6'd0});
                send_byte(8'hFF); send_byte(8'h80); send_byte(0);
            end
            16: begin
                if (argument !== 512) $fatal(1, "CMD16 block length");
                send_r1(0);
            end
            9, 10, 17: begin
                send_r1(0);
                if (active_fault == 2) begin forever_byte(8'hFF); return; end
                if (active_fault == 4) begin send_byte(8'h08); return; end
                repeat (token_delay) send_byte(8'hFF);
                send_byte(8'hFE);
                crc = 0;
                for (int index = 0; index < (op == 17 ? 512 : 16); index++) begin
                    send_byte(storage[index]);
                    if (aborted) $fatal(1, "CS released before complete read payload");
                    crc = data_crc(crc, storage[index]);
                end
                if (active_fault == 3) crc ^= 16'h0001;
                send_byte(crc[15:8]); send_byte(crc[7:0]);
                if (aborted) $fatal(1, "CS released before read CRC");
            end
            24: begin
                send_r1(0);
                host_byte = 8'hFF;
                while (!aborted && host_byte == 8'hFF) exchange(8'hFF, host_byte);
                if (aborted || host_byte != 8'hFE) $fatal(1, "missing write token");
                crc = 0;
                for (int index = 0; index < 512; index++) begin
                    exchange(8'hFF, incoming[index]);
                    if (aborted) $fatal(1, "CS released before complete write payload");
                    crc = data_crc(crc, incoming[index]);
                end
                exchange(8'hFF, host_byte); received_crc[15:8] = host_byte;
                exchange(8'hFF, host_byte); received_crc[7:0] = host_byte;
                if (received_crc !== crc) $fatal(1, "write data CRC %h expected %h", received_crc, crc);
                if (active_fault == 11) begin forever_byte(8'hFF); return; end
                send_byte(8'hFF); // Exercise response polling and upper-bit masking.
                if (active_fault == 5) send_byte(8'hEB);
                else if (active_fault == 6) send_byte(8'hED);
                else if (active_fault == 12) send_byte(8'h1F);
                else begin
                    send_byte(8'hE5);
                    for (int index = 0; index < 512; index++) storage[index] = incoming[index];
                end
                if (active_fault == 7) begin forever_byte(0); return; end
                if (active_fault != 13) repeat (5) send_byte(0);
                send_byte(8'hFF);
            end
            13: begin
                send_r1(0);
                send_byte(active_fault == 10 ? 8'h04 : 8'h00);
            end
            38: begin
                send_r1(0); repeat (3) send_byte(0); send_byte(8'hFF);
            end
            63: send_r1(8'h04);
            default: send_r1(initialized ? 8'h00 : 8'h01);
        endcase
    endtask

    initial begin
        reg [15:0] check_crc;
        check_crc = 0;
        for (int index = 0; index < 512; index++) begin
            storage[index] = 8'(index ^ (index >> 8) ^ 8'hA5);
            check_crc = data_crc(check_crc, 8'hFF);
        end
        if (check_crc != 16'h7FA1) $fatal(1, "card model CRC16 reference vector");
        forever begin
            if (!reset_n) begin
                initialized = 0; app_pending = 0; init_attempts = 0;
                wait (reset_n);
            end
            @(negedge cs or negedge reset_n);
            if (reset_n) begin
                aborted = 0;
                serve_command();
                wait (cs || !reset_n);
            end
            miso = 1;
        end
    end
endmodule
