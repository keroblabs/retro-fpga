`timescale 1ns/1ps
// Independent pin-level pair of parallel W9825G6KH x16 devices, BL=1.
// Checks commands at chip sampling edges, not FSM states. Sparse storage
// distinguishes all banks/rows/columns, and DQ is delayed by worst-case tAC.
// This is a regression model, not a replacement for manufacturer/STA signoff.
module sdram_device_model #(
    parameter real PERIOD_NS = 10.0,
    parameter integer CL = 2,
    parameter integer SPEED_GRADE = 6,
    parameter real TAC_NS = (CL == 2) ? 6.0 : ((SPEED_GRADE == 5) ? 4.5 : ((SPEED_GRADE == 6) ? 5.0 : 5.4)),
    parameter real RETURN_DELAY_NS = 0.6,
    parameter integer REFI_NS = 7812
) (
    input wire clk, reset_n, cke,
    input wire [3:0] command,
    input wire [12:0] addr,
    input wire [1:0] ba,
    input wire [3:0] dqm,
    input wire fpga_drive,
    inout wire [31:0] dq,
    output integer runtime_refreshes = 0,
    output integer max_refresh_gap = 0
);
    bit [31:0] storage [int unsigned];
    bit bank_open [4];
    bit [12:0] row [4];
    real last_act [4], last_pre [4];
    integer last_write [4];
    real last_ref = -1e9, last_mode = -1e9, last_any_act = -1e9;
    real startup = 0.0;
    bit initialized = 0, precharged = 0, chip_drive = 0;
    integer init_refs = 0, cycle = 0, read_due = -100, epoch = 0;
    reg [31:0] chip_data = 32'hdeadbeef, read_word;
    reg [3:0] mask0 = 4'b1111, mask1 = 4'b1111;
    wire [31:0] delayed_data;
    wire delayed_drive;
    assign #(RETURN_DELAY_NS) delayed_data = chip_data;
    assign #(RETURN_DELAY_NS) delayed_drive = chip_drive;
    assign dq = delayed_drive ? delayed_data : 32'bz;

    localparam real TRCD_NS = (SPEED_GRADE == 75) ? 20.0 : ((SPEED_GRADE == 5) ? 15.0 : 18.0);
    localparam real TRP_NS = TRCD_NS;
    localparam real TRAS_NS = (SPEED_GRADE == 75) ? 45.0 : ((SPEED_GRADE == 5) ? 40.0 : 42.0);
    localparam real TRC_NS = (SPEED_GRADE == 75) ? 65.0 : ((SPEED_GRADE == 5) ? 55.0 : 60.0);

    function automatic bit [31:0] load_word(input int unsigned index);
        bit [23:0] logical_address, upper_address;
        logical_address = {index[23:22], index[19:9], index[8:0], 2'b00};
        upper_address = logical_address + 24'd2;
        if (storage.exists(index)) return storage[index];
        // Different initial data in each chip detects swapped/duplicated halves.
        return {16'hc351 ^ upper_address[15:0] ^ {2{upper_address[23:16]}},
                16'hc351 ^ logical_address[15:0] ^ {2{logical_address[23:16]}}};
    endfunction

    initial begin
        if ((CL != 2 && CL != 3) ||
            PERIOD_NS < ((CL == 2) ? ((SPEED_GRADE == 75) ? 10.0 : 7.5) :
                        ((SPEED_GRADE == 5) ? 5.0 : ((SPEED_GRADE == 6) ? 6.0 : 7.5))))
            $fatal(1, "W9825G6KH model clock/CAS rating exceeded");
        for (int b = 0; b < 4; b++) begin
            bank_open[b] = 0;
            row[b] = 0;
            last_act[b] = -1e9;
            last_pre[b] = -1e9;
            last_write[b] = -1000;
        end
    end
    // Reset metadata represents a controller reinitialization epoch, not a
    // physical RAM reset. Keep storage/open-bank state until PRECHARGE arrives.
    // Aborted read output is discarded; retention through reset is not tested.
    always @(negedge reset_n) begin
        epoch++;
        initialized = 0;
        precharged = 0;
        init_refs = 0;
        read_due = -100;
        chip_drive = 0;
        runtime_refreshes = 0;
        max_refresh_gap = 0;
    end
    always @(posedge reset_n) startup = $realtime;
    always @(delayed_drive or fpga_drive) begin
        if (reset_n && delayed_drive && fpga_drive)
            $fatal(1, "SDRAM DQ contention");
    end

    always @(posedge clk) begin : sample_chip
        int unsigned index;
        bit [31:0] value;
        bit [3:0] output_mask;
        integer launch_epoch;
        real now_ns;
        now_ns = $realtime;
        cycle++;
        output_mask = mask1;
        mask1 = mask0;
        mask0 = dqm;
        if (reset_n && cke) begin
            if (initialized && now_ns - last_ref > REFI_NS + 0.001)
                $fatal(1, "refresh starved: %0.3f ns", now_ns-last_ref);
            if (command != 4'b0111 && command != 4'b1111) begin
                if (now_ns - startup < 200000.0)
                    $fatal(1, "command before stable power-up delay");
                if (command != 4'b0010 && command != 4'b0001 &&
                    command != 4'b0000 && !initialized)
                    $fatal(1, "access before mode initialization");
                if (now_ns - last_ref < TRC_NS - 0.001)
                    $fatal(1, "tRC refresh recovery violation");
                if (now_ns - last_mode < 2.0*PERIOD_NS - 0.001)
                    $fatal(1, "tMRD violation");
            end
            case (command)
                4'b0011: begin // ACTIVE
                    if (bank_open[ba] || now_ns-last_pre[ba] < TRP_NS-0.001 ||
                        now_ns-last_act[ba] < TRC_NS-0.001 ||
                        now_ns-last_any_act < 2.0*PERIOD_NS-0.001)
                        $fatal(1, "ACTIVE bank/tRP/tRC/tRRD violation");
                    bank_open[ba] = 1;
                    row[ba] = addr;
                    last_act[ba] = now_ns;
                    last_any_act = now_ns;
                end
                4'b0101, 4'b0100: begin // READ or WRITE
                    if (!bank_open[ba] || now_ns-last_act[ba] < TRCD_NS-0.001)
                        $fatal(1, "CAS without active bank or tRCD violation");
                    if (addr[12:9] != 0 || row[ba][12:11] != 0)
                        $fatal(1, "unexpected AP/upper column or unexposed row bits");
                    index = (int'(ba) << 22) | (int'(row[ba]) << 9) | int'(addr[8:0]);
                    if (command == 4'b0101) begin
                        if (dqm != 0 || fpga_drive)
                            $fatal(1, "masked/driven READ");
                        read_word = load_word(index);
                        read_due = cycle + CL;
                    end else begin
                        if (!fpga_drive || chip_drive)
                            $fatal(1, "WRITE without exclusive FPGA DQ drive");
                        value = load_word(index);
                        if (!dqm[0]) value[7:0] = dq[7:0];
                        if (!dqm[1]) value[15:8] = dq[15:8];
                        if (!dqm[2]) value[23:16] = dq[23:16];
                        if (!dqm[3]) value[31:24] = dq[31:24];
                        if (!$onehot(~dqm)) $fatal(1, "byte WRITE must unmask exactly one of four lanes");
                        storage[index] = value;
                        last_write[ba] = cycle;
                    end
                end
                4'b0010: begin // PRECHARGE
                    if (!addr[10]) $fatal(1, "expected PRECHARGE ALL");
                    for (int b = 0; b < 4; b++) begin
                        if (bank_open[b] && (now_ns-last_act[b] < TRAS_NS-0.001 ||
                            cycle-last_write[b] < 2))
                            $fatal(1, "tRAS or two-clock tWR violation");
                        if (initialized && bank_open[b] && now_ns-last_act[b] > 100000.0)
                            $fatal(1, "tRAS maximum violation");
                        bank_open[b] = 0;
                        last_pre[b] = now_ns;
                    end
                    precharged = 1;
                end
                4'b0001: begin // AUTO REFRESH
                    if (!precharged) $fatal(1, "refresh before initial precharge");
                    for (int b = 0; b < 4; b++)
                        if (bank_open[b] || now_ns-last_pre[b] < TRP_NS-0.001)
                            $fatal(1, "refresh with open/precharging bank");
                    if (initialized) begin
                        runtime_refreshes++;
                        if ($rtoi(now_ns-last_ref) > max_refresh_gap)
                            max_refresh_gap = $rtoi(now_ns-last_ref);
                    end else init_refs++;
                    last_ref = now_ns;
                end
                4'b0000: begin // LOAD MODE
                    if (!precharged || init_refs != 8 || ba != 0 ||
                        addr != (13'h0200 | (13'(CL) << 4)))
                        $fatal(1, "invalid initialization/MODE code");
                    for (int b = 0; b < 4; b++)
                        if (bank_open[b]) $fatal(1, "MODE with open bank");
                    last_mode = now_ns;
                    initialized = 1;
                end
                4'b0111, 4'b1111: begin end
                default: $fatal(1, "unexpected SDRAM command %04b", command);
            endcase

            if (cycle == read_due) begin
                if (output_mask != 0) $fatal(1, "DQM read pipeline masked single word");
                launch_epoch = epoch;
                #(TAC_NS);
                if (reset_n && launch_epoch == epoch) begin
                    chip_data = read_word;
                    chip_drive = 1;
                end
            end else if (cycle == read_due+1) begin
                launch_epoch = epoch;
                #(TAC_NS);
                if (launch_epoch == epoch) chip_drive = 0;
            end
        end
    end
endmodule
