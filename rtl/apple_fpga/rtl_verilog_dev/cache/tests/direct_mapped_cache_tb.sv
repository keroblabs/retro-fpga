`timescale 1ns/1ps
module direct_mapped_cache_tb #(
    parameter integer ADDR_WIDTH = 24,
    parameter integer INDEX_BITS = 8,
    parameter integer PARALLEL_READS = 0,
    parameter integer CLOCK_HZ = 100_000_000
);
    localparam integer LINE_COUNT = 2 ** INDEX_BITS;
    localparam real HALF_NS = 500_000_000.0 / CLOCK_HZ;
    localparam bit [ADDR_WIDTH-1:0] WORD_A = ADDR_WIDTH'(4);
    localparam bit [ADDR_WIDTH-1:0] WORD_B = WORD_A ^ ADDR_WIDTH'(4 * LINE_COUNT);
    localparam bit [ADDR_WIDTH-1:0] WORD_C = ADDR_WIDTH'(8);
    reg clk = 0, reset_n = 0, cpu_rd = 0, cpu_wr = 0, cpu_invalidate = 0;
    always #(HALF_NS) clk = ~clk;
    reg [ADDR_WIDTH-1:0] cpu_addr = 0;
    reg [7:0] cpu_wdata = 0;
    wire [31:0] cpu_rdata;
    wire cpu_req_ready, cpu_done, cpu_overflow, cpu_hit;
    wire [ADDR_WIDTH-1:0] mem_addr;
    wire [7:0] mem_wdata;
    wire mem_rd, mem_wr, mem_abort, mem_req_ready;
    reg [31:0] mem_rdata = 0;
    reg mem_done = 0, mem_abort_ack = 0, mem_abort_late = 0;
    reg allow_requests = 1, force_late = 0, poison_read = 0;
    integer memory_latency = 4, acknowledgement_delay = 0;
    reg memory_pending = 0, abort_pending = 0, active_launched = 0;
    reg pending_write = 0;
    reg [ADDR_WIDTH-1:0] pending_address = 0;
    reg [7:0] pending_data = 0;
    integer remaining_cycles = 0, abort_cycles = 0;
    integer accepted_cpu = 0, completed_cpu = 0, canceled_cpu = 0;
    integer memory_reads = 0, memory_writes = 0, cancellations = 0;
    integer late_attempts = 0, activations = 0, cycle_number = 0;
    integer last_response_cycle = 0;
    bit cpu_pending = 0, memory_outstanding = 0, previous_done = 0;
    bit score_read = 0, backing_completed = 0;
    bit [ADDR_WIDTH-1:0] score_address = 0;
    bit [7:0] score_wdata = 0;
    bit [31:0] score_value = 0;
    bit [7:0] reference_bytes[int unsigned];
    bit [7:0] backing_bytes[int unsigned];
    bit ideal_valid[LINE_COUNT];
    bit [ADDR_WIDTH-1:0] ideal_word[LINE_COUNT];

    assign mem_req_ready = reset_n && allow_requests && !memory_pending && !abort_pending;
    direct_mapped_cache #(.ADDR_WIDTH(ADDR_WIDTH), .INDEX_BITS(INDEX_BITS),
        .PARALLEL_READS(PARALLEL_READS)) dut (
        .clk(clk), .reset_n(reset_n), .cpu_addr(cpu_addr), .cpu_rd(cpu_rd), .cpu_wr(cpu_wr),
        .cpu_invalidate(cpu_invalidate),
        .cpu_wdata(cpu_wdata), .cpu_rdata(cpu_rdata), .cpu_req_ready(cpu_req_ready),
        .cpu_done(cpu_done), .cpu_overflow(cpu_overflow), .cpu_hit(cpu_hit), .mem_addr(mem_addr),
        .mem_rd(mem_rd), .mem_wr(mem_wr), .mem_wdata(mem_wdata), .mem_rdata(mem_rdata),
        .mem_req_ready(mem_req_ready), .mem_done(mem_done),
        .mem_rdata_valid(mem_done && !pending_write), .mem_abort(mem_abort),
        .mem_abort_ack(mem_abort_ack), .mem_abort_late(mem_abort_late)
    );

    function automatic bit [7:0] initial_byte(input bit [ADDR_WIDTH-1:0] address);
        return 8'(int'(address) ^ (int'(address) >> 8) ^ (int'(address) >> 16) ^ 32'hc3);
    endfunction

    function automatic bit [31:0] reference_word(input bit [ADDR_WIDTH-1:0] address);
        bit [ADDR_WIDTH-1:0] base, byte_address;
        bit [31:0] value;
        base = {address[ADDR_WIDTH-1:2], 2'b00};
        for (int lane = 0; lane < 4; lane++) begin
            byte_address = base + ADDR_WIDTH'(lane);
            value[lane*8 +: 8] = reference_bytes.exists(int'(byte_address)) ?
                reference_bytes[int'(byte_address)] : initial_byte(byte_address);
        end
        return value;
    endfunction

    function automatic bit [31:0] backing_word(input bit [ADDR_WIDTH-1:0] address);
        bit [ADDR_WIDTH-1:0] base, byte_address;
        bit [31:0] value;
        base = {address[ADDR_WIDTH-1:2], 2'b00};
        for (int lane = 0; lane < 4; lane++) begin
            byte_address = base + ADDR_WIDTH'(lane);
            value[lane*8 +: 8] = backing_bytes.exists(int'(byte_address)) ?
                backing_bytes[int'(byte_address)] : initial_byte(byte_address);
        end
        return value;
    endfunction

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            memory_pending <= 0;
            abort_pending <= 0;
            active_launched <= 0;
            remaining_cycles <= 0;
            abort_cycles <= 0;
            mem_done <= 0;
            mem_abort_ack <= 0;
            mem_abort_late <= 0;
            mem_rdata <= 0;
        end else begin
            mem_done <= 0;
            mem_abort_ack <= 0;
            mem_abort_late <= 0;
            if (abort_pending) begin
                if (abort_cycles == 1) begin
                    abort_pending <= 0;
                    mem_abort_ack <= 1;
                end else begin
                    abort_cycles <= abort_cycles - 1;
                end
            end
            if ((mem_rd || mem_wr) && mem_req_ready) begin
                pending_address <= mem_addr;
                pending_data <= mem_wdata;
                pending_write <= mem_wr;
                active_launched <= force_late;
                remaining_cycles <= memory_latency;
                if (memory_latency == 0) begin
                    if (mem_wr) backing_bytes[int'(mem_addr)] = mem_wdata;
                    else begin
                        mem_rdata <= backing_word(mem_addr);
                        activations++;
                    end
                    mem_done <= 1;
                end else begin
                    memory_pending <= 1;
                    if (force_late && mem_rd) activations++;
                end
            end else if (memory_pending) begin
                if (mem_abort && !pending_write) begin
                    if (force_late || active_launched) begin
                        mem_abort_late <= 1;
                        late_attempts++;
                    end else begin
                        memory_pending <= 0;
                        cancellations++;
                        if (acknowledgement_delay == 0) mem_abort_ack <= 1;
                        else begin
                            abort_pending <= 1;
                            abort_cycles <= acknowledgement_delay;
                        end
                    end
                end else begin
                    if (!pending_write && !active_launched) begin
                        active_launched <= 1;
                        activations++;
                    end
                    if (remaining_cycles == 1) begin
                        if (pending_write) backing_bytes[int'(pending_address)] = pending_data;
                        else mem_rdata <= backing_word(pending_address) ^
                            (poison_read ? 32'hbad0f00d : 32'd0);
                        memory_pending <= 0;
                        mem_done <= 1;
                    end else begin
                        remaining_cycles <= remaining_cycles - 1;
                    end
                end
            end
        end
    end

    always @(posedge clk or negedge reset_n) begin : scoreboard
        if (!reset_n) begin
            if (cpu_pending) canceled_cpu++;
            cpu_pending = 0;
            memory_outstanding = 0;
            previous_done = 0;
            backing_completed = 0;
        end else begin
            cycle_number++;
            if ((cpu_rd ^ cpu_wr) && !cpu_invalidate && cpu_req_ready) begin
                if (cpu_pending) $fatal(1, "accepted overlapping CPU request");
                cpu_pending = 1;
                score_read = cpu_rd;
                score_address = cpu_addr;
                score_wdata = cpu_wdata;
                score_value = reference_word(cpu_addr);
                backing_completed = 0;
                if (cpu_wr) reference_bytes[int'(cpu_addr)] = cpu_wdata;
                accepted_cpu++;
            end
            if (mem_rd && mem_wr) $fatal(1, "simultaneous memory read/write");
            if (mem_rd || mem_wr) begin
                if (!mem_req_ready || memory_outstanding)
                    $fatal(1, "repeated or unaccepted memory request");
                if (mem_rd != score_read ||
                    mem_addr != (score_read ? {score_address[ADDR_WIDTH-1:2], 2'b00} : score_address))
                    $fatal(1, "memory request lost captured operation/address");
                if (mem_wr && mem_wdata != score_wdata)
                    $fatal(1, "memory write lost captured byte");
                memory_outstanding = 1;
                if (mem_rd) memory_reads++;
                else memory_writes++;
            end
            if (mem_done || mem_abort_ack) begin
                if (!memory_outstanding || (mem_done && mem_abort_ack))
                    $fatal(1, "unsolicited or conflicting memory retirement");
                memory_outstanding = 0;
                if (mem_done) backing_completed = 1;
            end
            #0.001;
            if (cpu_hit && !cpu_done) $fatal(1, "cache hit pulse without CPU response");
            if (cpu_done) begin
                if (!cpu_pending || previous_done) $fatal(1, "duplicate/stretched CPU response");
                if (score_read && cpu_rdata !== score_value)
                    $fatal(1, "read %h got=%08h expected=%08h", score_address, cpu_rdata, score_value);
                if (!score_read && !backing_completed)
                    $fatal(1, "CPU write completed before backing write");
                cpu_pending = 0;
                completed_cpu++;
                last_response_cycle = cycle_number;
            end
            if (memory_outstanding && cpu_req_ready)
                $fatal(1, "CPU ready before speculative request retired");
            previous_done = cpu_done;
        end
    end

    task automatic restart;
        @(negedge clk);
        reset_n = 0;
        cpu_rd = 0;
        cpu_wr = 0;
        cpu_invalidate = 0;
        allow_requests = 1;
        force_late = 0;
        poison_read = 0;
        memory_latency = 4;
        acknowledgement_delay = 0;
        for (int index = 0; index < LINE_COUNT; index++) ideal_valid[index] = 0;
        repeat (3) @(negedge clk);
        reset_n = 1;
        @(negedge clk);
        if (cpu_overflow || cpu_done || dut.valid_bits != 0)
            $fatal(1, "reset failed to clear control/validity");
    endtask

    task automatic invalidate(input bit [ADDR_WIDTH-1:0] address);
        integer reads_before, writes_before, responses_before, index;
        @(negedge clk);
        while (!cpu_req_ready) @(negedge clk);
        reads_before = memory_reads;
        writes_before = memory_writes;
        responses_before = completed_cpu;
        cpu_addr = address;
        cpu_invalidate = 1;
        @(negedge clk);
        cpu_invalidate = 0;
        cpu_addr = {ADDR_WIDTH{1'b1}};
        index = (int'(address) >> 2) & (LINE_COUNT - 1);
        ideal_valid[index] = 0;
        if (dut.valid_bits[index] || cpu_done || !cpu_req_ready ||
            memory_reads != reads_before || memory_writes != writes_before ||
            completed_cpu != responses_before)
            $fatal(1, "invalidation did not clear the entry without memory traffic/response");
    endtask

    task automatic access(input bit write_access, input bit [ADDR_WIDTH-1:0] address,
        input bit [7:0] value, input bit expected_hit);
        integer reads_before, writes_before, cancels_before, commands_before;
        integer target, accepted_cycle, index;
        bit speculative_accepted, rejected_abort;
        @(negedge clk);
        while (!cpu_req_ready) @(negedge clk);
        reads_before = memory_reads;
        writes_before = memory_writes;
        cancels_before = cancellations;
        commands_before = activations;
        target = completed_cpu + 1;
        speculative_accepted = !write_access && (PARALLEL_READS != 0) && mem_req_ready;
        rejected_abort = force_late;
        cpu_addr = address;
        cpu_wdata = value;
        cpu_wr = write_access;
        cpu_rd = !write_access;
        @(posedge clk);
        #0.002;
        accepted_cycle = cycle_number;
        index = (int'(address) >> 2) & (LINE_COUNT - 1);
        if (write_access && dut.valid_bits[index])
            $fatal(1, "write did not immediately invalidate indexed entry");
        @(negedge clk);
        cpu_rd = 0;
        cpu_wr = 0;
        cpu_addr = {ADDR_WIDTH{1'b1}};
        cpu_wdata = 8'hff;
        wait (completed_cpu == target);
        if (cpu_hit != (!write_access && expected_hit))
            $fatal(1, "cache hit pulse disagrees with expected hit/miss");
        if (!write_access && expected_hit && last_response_cycle != accepted_cycle + 1)
            $fatal(1, "hit was not registered on the second rising edge");
        @(negedge clk);
        while (!cpu_req_ready) @(negedge clk);
        if (write_access) begin
            if (memory_writes != writes_before + 1 || memory_reads != reads_before)
                $fatal(1, "write allocated or issued incorrect request count");
            ideal_valid[index] = 0;
        end else begin
            if (memory_writes != writes_before || memory_reads != reads_before +
                int'(speculative_accepted || !expected_hit))
                $fatal(1, "read issued incorrect number of memory requests");
            if (expected_hit && speculative_accepted && !rejected_abort) begin
                if (cancellations != cancels_before + 1 || activations != commands_before)
                    $fatal(1, "hit did not cancel without an access command");
            end else if (!expected_hit || (speculative_accepted && rejected_abort)) begin
                if (activations != commands_before + 1) $fatal(1, "missing/duplicate memory access");
            end
            ideal_valid[index] = 1;
            ideal_word[index] = {address[ADDR_WIDTH-1:2], 2'b00};
        end
    endtask

    initial begin
        #200_000;
        $fatal(1, "cache test timed out");
    end

    initial begin : tests
        integer accepted_before, response_target, index;
        bit [ADDR_WIDTH-1:0] random_address;
        bit random_write, random_hit;
        restart();
        access(1, WORD_B + ADDR_WIDTH'(2), 8'h37, 0);
        access(0, WORD_A, 0, 0);
        access(0, WORD_A, 0, 1);
        for (int lane = 0; lane < 4; lane++) access(0, WORD_A + ADDR_WIDTH'(lane), 0, 1);
        access(0, WORD_C, 0, 0);
        access(0, WORD_C, 0, 1);
        access(0, WORD_A, 0, 1);
        access(0, WORD_B, 0, 0);
        access(0, WORD_A, 0, 0);
        access(0, WORD_B, 0, 0);
        access(0, WORD_A, 0, 0);
        access(1, WORD_B + ADDR_WIDTH'(1), 8'he9, 0);
        access(0, WORD_A, 0, 0);
        access(0, WORD_A, 0, 1);
        for (int lane = 0; lane < 4; lane++) begin
            access(1, WORD_A + ADDR_WIDTH'(lane), 8'(lane * 53 + 7), 0);
            access(0, WORD_A, 0, 0);
            access(0, WORD_A, 0, 1);
        end
        access(0, WORD_C, 0, 1);
        // Snoop invalidation clears the whole indexed line, even for another tag.
        invalidate(WORD_A + ADDR_WIDTH'(3));
        access(0, WORD_C, 0, 1);
        access(0, WORD_A, 0, 0);
        invalidate(WORD_B);
        access(0, WORD_A, 0, 0);
        access(0, WORD_A, 0, 1);
        allow_requests = 0;
        access(0, WORD_A, 0, 1);
        fork
            begin repeat (6) @(negedge clk); allow_requests = 1; end
            begin access(0, WORD_B, 0, 0); end
        join
        if (PARALLEL_READS != 0) begin
            memory_latency = 8;
            force_late = 1;
            poison_read = 1;
            access(0, WORD_B, 0, 1);
            if (late_attempts != 1) $fatal(1, "late abort was not exercised");
            force_late = 0;
            poison_read = 0;
            access(0, WORD_B, 0, 1);
            acknowledgement_delay = 3;
            access(0, WORD_B, 0, 1);
            acknowledgement_delay = 0;
            memory_latency = 0;
            access(0, WORD_A, 0, 0);
            memory_latency = 4;
            access(0, WORD_A, 0, 1);
        end
        for (int request_number = 0; request_number < 80; request_number++) begin
            random_address = ADDR_WIDTH'($urandom_range(0, LINE_COUNT * 16 - 1));
            random_write = ($urandom_range(0, 3) == 0);
            index = (int'(random_address) >> 2) & (LINE_COUNT - 1);
            random_hit = ideal_valid[index] &&
                ideal_word[index] == {random_address[ADDR_WIDTH-1:2], 2'b00};
            access(random_write, random_address, 8'($urandom), random_hit);
        end
        restart();
        access(0, WORD_A, 0, 0);
        access(0, WORD_A, 0, 1);
        accepted_before = accepted_cpu;
        @(negedge clk);
        cpu_addr = WORD_A;
        cpu_rd = 1;
        cpu_wr = 1;
        @(negedge clk);
        cpu_rd = 0;
        cpu_wr = 0;
        if (!cpu_overflow || accepted_cpu != accepted_before)
            $fatal(1, "simultaneous CPU requests were not rejected");
        access(0, WORD_A, 0, 1);
        access(0, WORD_C, 0, 0);
        // An invalidation combined with a read/write is rejected without eviction.
        for (int write_access = 0; write_access < 2; write_access++) begin
            @(negedge clk);
            cpu_addr = WORD_C;
            cpu_invalidate = 1;
            cpu_rd = !1'(write_access);
            cpu_wr = 1'(write_access);
            @(negedge clk);
            cpu_invalidate = 0; cpu_rd = 0; cpu_wr = 0;
            access(0, WORD_C, 0, 1);
        end
        @(negedge clk);
        allow_requests = 0;
        response_target = completed_cpu + 1;
        cpu_addr = WORD_B;
        cpu_rd = 1;
        @(negedge clk);
        cpu_rd = 0;
        cpu_wr = 1;
        cpu_addr = WORD_C;
        cpu_wdata = 8'h91;
        @(negedge clk);
        cpu_wr = 0;
        cpu_invalidate = 1;
        @(negedge clk);
        cpu_invalidate = 0;
        allow_requests = 1;
        wait (completed_cpu == response_target);
        @(negedge clk);
        while (!cpu_req_ready) @(negedge clk);
        if (!cpu_overflow) $fatal(1, "busy request was not reported");
        access(0, WORD_C, 0, 1);
        @(negedge clk);
        memory_latency = 20;
        cpu_addr = WORD_A;
        cpu_rd = 1;
        @(negedge clk);
        cpu_rd = 0;
        wait (memory_pending);
        restart();
        access(0, WORD_A, 0, 0);
        access(0, WORD_A, 0, 1);
        if (cpu_overflow || cpu_pending || memory_outstanding ||
            completed_cpu + canceled_cpu != accepted_cpu)
            $fatal(1, "requests not fully accounted for");
        $display("PASS cache ADDR=%0d INDEX=%0d PARALLEL=%0d CLOCK=%0d accepted=%0d completed=%0d canceled=%0d reads=%0d writes=%0d aborts=%0d",
            ADDR_WIDTH, INDEX_BITS, PARALLEL_READS, CLOCK_HZ, accepted_cpu,
            completed_cpu, canceled_cpu, memory_reads, memory_writes, cancellations);
        $finish;
    end
endmodule
