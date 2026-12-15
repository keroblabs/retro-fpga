`timescale 1ns/1ps
module sdram_block_tb #(
    parameter integer CLOCK_HZ = 100_700_000,
    parameter integer CL = 2,
    parameter integer SPEED_GRADE = 6,
    parameter integer QUEUE_DEPTH = 2,
    parameter integer REFI_NS = 7812,
    parameter integer GUARD = 1
);
    localparam real HALF_NS = 500_000_000.0 / CLOCK_HZ;
    localparam real PERIOD_NS = 2.0 * HALF_NS;
    reg clk = 0, reset_n = 0, req = 0, rw = 1, refresh_req = 0;
    always #(HALF_NS) clk = ~clk;
    reg [23:0] address = 0;
    reg [7:0] wdata = 0;
    wire [31:0] dq;
    wire [12:0] addr;
    wire [1:0] ba;
    wire [3:0] dqm;
    wire cs, ras, cas, we, ready, request_ready, done, valid, sd_clk, cke;
    wire refresh_request_ready, refresh_done, read_captured;
    wire debug_refresh, debug_active;
    wire [31:0] rdata;
    sdram_block #(.CLOCK_HZ(CLOCK_HZ), .CAS_LATENCY(CL), .SPEED_GRADE(SPEED_GRADE),
        .REQUEST_DEPTH(QUEUE_DEPTH), .T_REFI_NS(REFI_NS),
        .TIMING_GUARD_CYCLES(GUARD)) dut (
        .clk(clk), .reset_n(reset_n), .BRIDGE_address(address),
        .BRIDGE_req(req), .BRIDGE_req_ready(request_ready), .BRIDGE_rw(rw),
        .BRIDGE_wdata(wdata), .BRIDGE_rdata(rdata),
        .BRIDGE_done(done), .BRIDGE_rdata_valid(valid), .SD_data(dq),
        .BRIDGE_read_captured(read_captured),
        .BRIDGE_refresh_req(refresh_req), .BRIDGE_refresh_req_ready(refresh_request_ready),
        .BRIDGE_refresh_done(refresh_done),
        .SD_addr(addr), .SD_ba(ba), .SD_dqm(dqm), .SD_cs(cs), .SD_ras(ras),
        .SD_cas(cas), .SD_we(we), .SD_ready(ready), .SD_clk(sd_clk), .SD_cke(cke),
        .DEBUG_refresh(debug_refresh), .DEBUG_active(debug_active)
    );
    // Model clock/output skew while preserving next-edge command sampling:
    // command pin arrival at +1.6 ns, chip clock at +0.4 ns, DQ return +0.6 ns.
    wire chip_clk;
    wire [3:0] chip_cmd;
    wire [12:0] chip_addr;
    wire [1:0] chip_ba;
    wire [3:0] chip_dqm;
    wire chip_cke;
    assign #0.4 chip_clk = sd_clk;
    assign #1.6 chip_cmd = {cs, ras, cas, we};
    assign #1.6 chip_addr = addr;
    assign #1.6 chip_ba = ba;
    assign #1.6 chip_dqm = dqm;
    assign #1.6 chip_cke = cke;
    integer refreshes, max_gap;
    sdram_device_model #(.PERIOD_NS(PERIOD_NS), .CL(CL),
        .SPEED_GRADE(SPEED_GRADE), .REFI_NS(REFI_NS)) ram (
        .clk(chip_clk), .reset_n(reset_n), .cke(chip_cke), .command(chip_cmd),
        .addr(chip_addr), .ba(chip_ba), .dqm(chip_dqm), .dq(dq),
        .fpga_drive(dut.oe_write), .runtime_refreshes(refreshes),
        .max_refresh_gap(max_gap)
    );

    typedef struct packed { bit rd; bit [31:0] data; bit measure; int tick; } response_t;
    response_t responses[$];
    bit [31:0] reference_words[int unsigned];
    integer accepted = 0, completed = 0, total_completed = 0;
    integer accepted_reads = 0, accepted_writes = 0;
    integer read_commands = 0, write_commands = 0;
    integer accepted_refresh = 0, completed_refresh = 0;
    integer max_observed_gap = 0, observed_refreshes = 0;
    bit prev_done = 0, prev_valid = 0, prev_refresh_done = 0;
    bit captured_pending = 0;
    bit [10:0] states_seen = 0;
    bit [31:0] random_state = 32'h12345678;
    bit measure_next = 0;
    integer ticks = 0, read_latency = 0, write_latency = 0;

    function automatic bit [31:0] expected_word(input bit [23:0] a);
        int unsigned key;
        bit [23:0] aligned, upper;
        key = int'(a) >> 2;
        aligned = a & 24'hfffffc;
        upper = aligned + 24'd2;
        if (reference_words.exists(key)) return reference_words[key];
        return {16'hc351 ^ upper[15:0] ^ {2{upper[23:16]}},
                16'hc351 ^ aligned[15:0] ^ {2{aligned[23:16]}}};
    endfunction
    function automatic bit [31:0] random_next;
        random_state = random_state * 32'd1664525 + 32'd1013904223;
        return random_state;
    endfunction

    always @(negedge reset_n) begin
        responses.delete();
        accepted = 0;
        completed = 0;
        accepted_reads = 0;
        accepted_writes = 0;
        accepted_refresh = 0;
        completed_refresh = 0;
        prev_done = 0;
        prev_valid = 0;
        prev_refresh_done = 0;
        captured_pending = 0;
    end
    always @(posedge clk) begin : scoreboard
        response_t item;
        bit [31:0] word_value;
        bit [23:0] base;
        bit expect_refresh;
        ticks++;
        expect_refresh = reset_n && ready && (dut.state == dut.ST_IDLE) &&
            (dut.refresh_pending || (refresh_req && refresh_request_ready));
        if (reset_n && refresh_req && refresh_request_ready) accepted_refresh++;
        if (reset_n && req && request_ready) begin
            item.rd = rw;
            item.measure = measure_next;
            item.tick = ticks;
            base = address & 24'hfffffc;
            if (rw) item.data = expected_word(base);
            else begin
                word_value = expected_word(address);
                word_value[8*address[1:0] +: 8] = wdata;
                reference_words[int'(address) >> 2] = word_value;
                item.data = 0;
            end
            responses.push_back(item);
            accepted++;
            if (rw) accepted_reads++;
            else accepted_writes++;
        end
        #0.002;
        if (reset_n) begin
            states_seen[dut.state] = 1;
            if (debug_active && debug_refresh) $fatal(1, "core debug flags overlap");
            if ({cs,ras,cas,we} == dut.CMD_REFRESH && !debug_refresh)
                $fatal(1, "core refresh command missing DEBUG_refresh");
            if (({cs,ras,cas,we} == dut.CMD_ACTIVE || {cs,ras,cas,we} == dut.CMD_READ ||
                 {cs,ras,cas,we} == dut.CMD_WRITE) && !debug_active)
                $fatal(1, "core access command missing DEBUG_active");
            if ((done && debug_active) || (refresh_done && debug_refresh))
                $fatal(1, "core debug busy flag did not clear at completion");
            if (expect_refresh && {cs,ras,cas,we} != dut.CMD_REFRESH)
                $fatal(1, "external refresh did not take priority at idle");
            if (refresh_done && (prev_refresh_done || completed_refresh == accepted_refresh ||
                                done || valid || dut.state != dut.ST_IDLE))
                $fatal(1, "unsolicited/stretched/premature refresh completion");
            if (refresh_done) completed_refresh++;
            if ((done && prev_done) || (valid && prev_valid))
                $fatal(1, "completion stretched beyond one clock");
            if (valid && !done) $fatal(1, "read-valid without completion");
            if (read_captured) begin
                if (!ready || !debug_active || done || valid || captured_pending ||
                    responses.size() == 0 || !responses[0].rd ||
                    rdata != responses[0].data)
                    $fatal(1, "invalid early read capture / data");
                captured_pending = 1;
            end
            if (done) begin
                if (!ready || responses.size() == 0) $fatal(1, "unsolicited completion");
                item = responses.pop_front();
                if (captured_pending != item.rd)
                    $fatal(1, "missing or unexpected early read capture");
                captured_pending = 0;
                if (valid != item.rd || (item.rd && rdata != item.data))
                    $fatal(1, "bad completion/data: rd=%0b valid=%0b got=%08h expected=%08h",
                           item.rd, valid, rdata, item.data);
                completed++;
                total_completed++;
                if (item.measure) begin
                    if (item.rd) read_latency = ticks - item.tick;
                    else write_latency = ticks - item.tick;
                end
            end
            if ((dut.state == dut.ST_IDLE || dut.state == dut.ST_REFRESH_WAIT) && dut.oe_write)
                $fatal(1, "DQ drive left enabled when idle/refreshing");
            prev_done = done;
            prev_valid = valid;
            prev_refresh_done = refresh_done;
            if (max_gap > max_observed_gap) max_observed_gap = max_gap;
            if (refreshes > observed_refreshes) observed_refreshes = refreshes;
        end
    end

    // Count physical commands independently of the controller's state machine.
    always @(posedge chip_clk or negedge reset_n) begin
        if (!reset_n) begin
            read_commands = 0;
            write_commands = 0;
        end else if (chip_cke) begin
            if (chip_cmd == 4'b0101) read_commands++;
            if (chip_cmd == 4'b0100) write_commands++;
        end
    end

    task automatic issue(input bit rd, input bit [23:0] a,
                         input bit [7:0] data,
                         input integer hold_clocks = 1);
        integer target;
        @(negedge clk);
        target = accepted + 1;
        address = a; wdata = data; rw = rd; req = 1;
        wait(accepted >= target);
        repeat(hold_clocks) @(negedge clk);
        req = 0;
        address = 24'hbadbad; wdata = 8'hff; rw = 1;
    endtask
    task automatic issue_refresh(input integer hold_clocks = 1);
        integer target;
        @(negedge clk);
        target = accepted_refresh + 1;
        refresh_req = 1;
        wait(accepted_refresh >= target);
        repeat(hold_clocks) @(negedge clk);
        refresh_req = 0;
    endtask
    task automatic drain;
        wait(completed == accepted && completed_refresh == accepted_refresh);
        repeat(2) @(negedge clk);
        if (read_commands != accepted_reads || write_commands != accepted_writes)
            $fatal(1, "expected one physical READ/WRITE per accepted request");
    endtask
    task automatic restart;
        @(negedge clk); reset_n = 0; req = 0; refresh_req = 0;
        #0.002;
        if ({cs,ras,cas,we} != 4'b1111 || dut.oe_write || cke || ready || done || valid ||
            refresh_done || read_captured || refresh_request_ready || debug_refresh || debug_active)
            $fatal(1, "unsafe asynchronous reset outputs");
        repeat(4) @(negedge clk);
        reset_n = 1;
    endtask
    task automatic reset_in_state(input bit [3:0] target, input bit write_access);
        drain();
        issue(!write_access, 24'hf00010, 8'h54);
        wait(dut.state == target);
        restart();
        wait(ready);
        // Establish known values after an aborted write; retention is unspecified.
        issue(0, 24'hf00010, 8'h76);
        issue(1, 24'hf00013, 0);
        drain();
    endtask
    task automatic overlap_with_state(input bit [3:0] target, input bit write_access);
        drain();
        issue(!write_access, 24'h111100, 8'h9c);
        wait(dut.state == target);
        issue(0, 24'h222203, 8'h3c);
        issue(1, 24'h222203, 0);
        drain();
    endtask

    initial begin
        // Global watchdog covers lost requests, full-queue deadlock, and init.
        #20_000_000;
        $fatal(1, "test timed out");
    end
    initial begin : stimulus
        bit [31:0] v;
        bit [23:0] a;
        integer before_count, before_refresh_count;
        restart();
        // Queue during initialization and hold a third request while full.
        issue(0, 24'h000000, 8'h57, 20);
        issue(0, 24'h000003, 8'h24);
        issue(1, 24'h000003, 0);
        drain();
        issue_refresh();
        drain();
        before_count = refreshes;
        issue_refresh(30);
        drain();
        if (refreshes != before_count+1 || accepted_refresh != 2 || completed_refresh != 2)
            $fatal(1, "early/held external refresh not serviced exactly once");
        before_count = refreshes;
        before_refresh_count = completed_refresh;
        wait(refreshes > before_count);
        repeat(2) @(negedge clk);
        if (completed_refresh != before_refresh_count)
            $fatal(1, "timeout refresh produced an external completion");
        wait(dut.state == dut.ST_IDLE);
        wait(int'(dut.refresh_count) == dut.REFRESH_THRESHOLD);
        before_count = refreshes;
        issue_refresh();
        drain();
        if (refreshes != before_count+1)
            $fatal(1, "external request and timeout were not coalesced");
        before_count = accepted_refresh;
        issue_refresh(900);
        drain();
        if (accepted_refresh != before_count+1 || completed_refresh != accepted_refresh)
            $fatal(1, "held external request repeated across timeout refreshes");
        for (int direction = 0; direction < 2; direction++) begin
            issue(1'(direction), 24'h000002, 8'h68);
            wait(dut.state == ((direction == 0) ? dut.ST_WRITE_WAIT : dut.ST_READ_WAIT));
            before_count = refreshes;
            issue_refresh();
            issue(1, 24'h000003, 0);
            drain();
            if (refreshes != before_count+1)
                $fatal(1, "external refresh lost while an access was active");
        end
        measure_next = 1;
        issue(0, 24'h000004, 8'h9a);
        drain();
        issue(1, 24'h000007, 0);
        drain();
        measure_next = 0;
        for (int offset = 0; offset < 4; offset++)
            issue(1, 24'(offset), 0);
        drain();

        for (int bank = 0; bank < 4; bank++) begin
            for (int lane = 0; lane < 4; lane++) begin
                a = (24'(bank) << 22) | 24'h001ffc | 24'(lane);
                issue(0, a, 8'h5c ^ 8'(bank*4+lane));
                for (int offset = 0; offset < 4; offset++)
                    issue(1, (a & 24'hfffffc) | 24'(offset), 0);
            end
        end
        // Distinguish adjacent logical rows and every physical bank boundary.
        for (int bank = 0; bank < 4; bank++) begin
            for (int n = 0; n < 3; n++) begin
                a = (24'(bank) << 22) | ((n == 0) ? 24'h0007fc :
                    ((n == 1) ? 24'h000800 : 24'h3ffffc));
                for (int lane = 0; lane < 4; lane++)
                    issue(0, a+24'(lane), 8'h20 ^ 8'(bank*12+n*4+lane));
                for (int offset = 0; offset < 4; offset++)
                    issue(1, a+24'(offset), 0);
            end
        end
        drain();
        // Conventional held read AND write requests complete exactly once,
        // with refresh still serviced while the request remains high.
        for (int direction = 0; direction < 2; direction++) begin
            @(negedge clk); before_count = accepted;
            rw = 1'(direction); address = 24'h000002;
            wdata = 8'hde; req = 1;
            wait(completed == before_count+1);
            repeat(900) @(negedge clk);
            if (accepted != before_count+1 || completed != before_count+1)
                $fatal(1, "held request repeated");
            req = 0;
            repeat(2) @(negedge clk);
        end
        overlap_with_state(dut.ST_RCD, 0);
        overlap_with_state(dut.ST_READ_WAIT, 0);
        overlap_with_state(dut.ST_READ_CLOSE, 0);
        overlap_with_state(dut.ST_WRITE_WAIT, 1);
        overlap_with_state(dut.ST_PRECHARGE_WAIT, 0);

        // Requests overlap refresh and all busy phases through the queue.
        wait(dut.state == dut.ST_REFRESH_WAIT);
        issue(0, 24'h123457, 8'hbe);
        issue(1, 24'h123457, 0);
        for (int n = 0; n < 1000; n++) begin
            v = random_next();
            a = {v[31:30], 11'(n % 11), v[10:0]};
            issue(v[29], a, v[7:0]);
            if ((n % 73) == 0) drain();
        end
        drain();
        if (observed_refreshes < 5 || max_observed_gap > REFI_NS)
            $fatal(1, "insufficient/unbounded stress refresh");

        issue(1, 24'h000003, 0);
        wait(dut.state == dut.ST_READ_WAIT);
        issue_refresh();
        restart();
        wait(ready);
        issue_refresh();
        wait(dut.state == dut.ST_REFRESH_WAIT);
        restart();
        wait(ready);
        drain();
        reset_in_state(dut.ST_RCD, 0);
        reset_in_state(dut.ST_READ_WAIT, 0);
        reset_in_state(dut.ST_READ_CLOSE, 0);
        reset_in_state(dut.ST_WRITE_WAIT, 1);
        reset_in_state(dut.ST_PRECHARGE_WAIT, 0);
        drain();
        wait(dut.state == dut.ST_REFRESH_WAIT);
        restart();
        wait(dut.state == dut.ST_INIT_REFRESH);
        restart();
        wait(ready);
        issue(1, 24'h000003, 0);
        drain();
        if (states_seen != 11'h7ff) $fatal(1, "not all controller states exercised: %03h", states_seen);
        $display("PASS core %0d Hz grade=%0d CL=%0d queue=%0d guard=%0d refi=%0d ns completions=%0d max_refresh=%0d ns read/write_latency=%0d/%0d clocks",
                 CLOCK_HZ, SPEED_GRADE, CL, QUEUE_DEPTH, GUARD, REFI_NS, total_completed,
                 max_observed_gap, read_latency, write_latency);
        $finish;
    end
endmodule
