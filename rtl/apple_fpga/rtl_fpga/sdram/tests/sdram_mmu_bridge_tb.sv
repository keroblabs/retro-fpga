`timescale 1ns/1ps
module sdram_mmu_bridge_tb #(
    parameter integer CLOCK_HZ = 100_700_000,
    parameter integer CL = 2,
    parameter integer SPEED_GRADE = 6,
    parameter integer REFI_NS = 7812,
    parameter integer CACHE_INDEX_BITS = 8
);
    localparam real HALF_NS = 500_000_000.0 / CLOCK_HZ;
    localparam integer PHASE_TICKS = (CLOCK_HZ / 50_000_000) * 24;
    localparam integer CACHE_LINE_COUNT = 2 ** CACHE_INDEX_BITS;
    localparam integer REFRESH_LIMIT_CYCLES = int'((64'(REFI_NS) * 64'(CLOCK_HZ)) / 64'd1000000000);
    localparam integer REFRESH_RECOVERY_CYCLES =
        int'((64'((SPEED_GRADE == 75) ? 65 : ((SPEED_GRADE == 5) ? 55 : 60)) * 64'(CLOCK_HZ) + 64'd999999999) / 64'd1000000000) + 1;
    localparam integer PRECHARGE_RECOVERY_CYCLES =
        int'((64'((SPEED_GRADE == 75) ? 20 : ((SPEED_GRADE == 5) ? 15 : 18)) * 64'(CLOCK_HZ) + 64'd999999999) / 64'd1000000000) + 1;
    localparam bit [23:0] CACHE_WORD = 24'h004004;
    localparam bit [23:0] CONFLICT_WORD = CACHE_WORD ^ 24'(4 * CACHE_LINE_COUNT);
    localparam bit [23:0] SPLIT_WORD = 24'h234004;
    localparam bit [23:0] SPLIT_CONFLICT = SPLIT_WORD ^ 24'(4 * CACHE_LINE_COUNT);
    reg clk = 0, reset_n = 0, cpu_phase = 0;
    reg cpu_rw = 1, cpu_m1 = 0;
    reg [23:0] cpu_addr = 0, video_addr = 0;
    reg [7:0] cpu_wdata = 0;
    always #(HALF_NS) clk = ~clk;
    wire [7:0] cpu_rdata;
    wire [31:0] video_rdata;
    wire cpu_valid, cpu_done, video_valid, phase_ready, phase_overrun;
    wire [31:0] dq;
    wire [12:0] addr;
    wire [1:0] ba;
    wire [3:0] dqm;
    wire cs, ras, cas, we, sd_clk, cke, ready;
    wire debug_refresh, debug_active;
    wire refresh_req = dut.hit_refresh_req;
    wire refresh_request_ready = dut.hit_refresh_ready;
    wire refresh_done = dut._unused_hit_refresh_done;
    sdram_mmu_bridge #(.CLOCK_HZ(CLOCK_HZ), .CAS_LATENCY(CL), .SPEED_GRADE(SPEED_GRADE), .T_REFI_NS(REFI_NS),
        .CACHE_INDEX_BITS(CACHE_INDEX_BITS)) dut (
        .clk(clk), .reset_n(reset_n), .cpu_phase(cpu_phase),
        .cpu_addr(cpu_addr), .cpu_rw(cpu_rw), .cpu_wdata(cpu_wdata),
        .cpu_m1(cpu_m1),
        .cpu_sdram_n(1'b0),
        .cpu_rdata(cpu_rdata), .cpu_rdata_valid(cpu_valid), .cpu_done(cpu_done),
        .video_addr(video_addr), .video_rdata(video_rdata),
        .video_rdata_valid(video_valid), .phase_ready(phase_ready), .phase_overrun(phase_overrun),
        .SD_data(dq), .SD_addr(addr), .SD_ba(ba), .SD_dqm(dqm),
        .SD_cs(cs), .SD_ras(ras), .SD_cas(cas), .SD_we(we), .SD_clk(sd_clk),
        .SD_cke(cke), .SD_ready(ready),
        .DEBUG_refresh(debug_refresh), .DEBUG_active(debug_active)
    );
    wire chip_clk, chip_cke;
    wire [3:0] chip_cmd;
    wire [12:0] chip_addr;
    wire [1:0] chip_ba;
    wire [3:0] chip_dqm;
    assign #0.4 chip_clk = sd_clk;
    assign #1.6 chip_cmd = {cs,ras,cas,we};
    assign #1.6 chip_addr = addr;
    assign #1.6 chip_ba = ba;
    assign #1.6 chip_dqm = dqm;
    assign #1.6 chip_cke = cke;
    integer refreshes, max_gap;
    sdram_device_model #(.PERIOD_NS(2.0*HALF_NS), .CL(CL),
        .SPEED_GRADE(SPEED_GRADE), .REFI_NS(REFI_NS)) ram (
        .clk(chip_clk), .reset_n(reset_n), .cke(chip_cke), .command(chip_cmd),
        .addr(chip_addr), .ba(chip_ba), .dqm(chip_dqm), .dq(dq),
        .fpga_drive(dut.controller.oe_write), .runtime_refreshes(refreshes),
        .max_refresh_gap(max_gap)
    );
    typedef struct packed {
        bit owner_cpu;
        bit instruction;
        bit write_access;
        bit needs_memory;
        bit [23:0] address;
        bit [7:0] write_byte;
        bit [31:0] value;
        int tick;
    } response_t;
    response_t responses[$];
    bit [7:0] reference_bytes[int unsigned];
    bit shadow_valid[2][CACHE_LINE_COUNT];
    bit [23:0] shadow_word[2][CACHE_LINE_COUNT];
    bit score_seen = 0, score_phase = 0;
    bit phase_dispatched = 0;
    bit previous_cpu_done = 0, previous_video_valid = 0, previous_refresh_done = 0;
    bit [7:0] previous_cpu_data = 0;
    bit [31:0] previous_video_data = 0;
    integer accepted = 0, dispatched = 0, completed = 0, total_completed = 0;
    integer cpu_completed = 0, video_completed = 0;
    integer accepted_refresh = 0, completed_refresh = 0, stretched_phases = 0;
    integer worst_refresh_gap = 0;
    integer cpu_hits = 0, total_cpu_hits = 0, expected_dispatches = 0, ticks = 0;
    integer instruction_hits = 0, data_hits = 0, instruction_misses = 0, data_misses = 0;
    integer hit_refresh_events = 0, total_hit_refreshes = 0;
    integer blocked_refresh_cycles = 0, backup_refreshes = 0;
    bit phase_had_active = 0, expected_active = 0, refresh_seen = 0;
    bit cpu_read_draining = 0;
    integer read_capture_tick = -1, early_cpu_reads = 0;
    bit previous_debug_refresh = 0, previous_debug_active = 0;
    integer access_close_tick = 0, refresh_end_tick = 0, last_refresh_tick = 0;
    integer debug_refresh_starts = 0, debug_active_starts = 0;
    integer debug_hit_refreshes = 0, debug_max_refresh_gap_ns = 0;

    function automatic bit [23:0] cpu_physical_address(input bit [23:0] address);
        if (address < 24'h020000)
            return ((address & 24'h00ffff) << 1) |
                24'(!address[16]);
        return address;
    endfunction

    function automatic bit [7:0] expected_byte(input bit [23:0] address);
        bit [23:0] aligned;
        bit [15:0] initial_word;
        if (reference_bytes.exists(int'(address))) return reference_bytes[int'(address)];
        aligned = address & 24'hfffffe;
        initial_word = 16'hc351 ^ aligned[15:0] ^ {aligned[23:16],aligned[23:16]};
        return address[0] ? initial_word[15:8] : initial_word[7:0];
    endfunction

    always @(negedge reset_n) begin
        responses.delete();
        score_seen = 0;
        phase_dispatched = 0;
        phase_had_active = 0;
        cpu_read_draining = 0;
        read_capture_tick = -1;
        expected_active = 0;
        refresh_seen = 0;
        previous_debug_refresh = 0;
        previous_debug_active = 0;
        access_close_tick = 0;
        refresh_end_tick = 0;
        last_refresh_tick = 0;
        for (int cache_number = 0; cache_number < 2; cache_number++)
            for (int index = 0; index < CACHE_LINE_COUNT; index++) shadow_valid[cache_number][index] = 0;
        accepted = 0; dispatched = 0; completed = 0;
        cpu_hits = 0; expected_dispatches = 0;
        cpu_completed = 0; video_completed = 0;
        accepted_refresh = 0; completed_refresh = 0;
        hit_refresh_events = 0;
        previous_cpu_done = 0; previous_video_valid = 0; previous_refresh_done = 0;
        previous_cpu_data = 0; previous_video_data = 0;
    end

    always @(posedge clk) begin : scoreboard
        response_t item;
        bit [23:0] base;
        integer index;
        ticks++;
        if (reset_n) begin
            if (ready && !cpu_read_draining && (!score_seen || cpu_phase != score_phase) && responses.size() == 0) begin
                score_seen = 1;
                score_phase = cpu_phase;
                item.owner_cpu = cpu_phase;
                item.instruction = cpu_phase && cpu_rw && cpu_m1;
                item.write_access = cpu_phase && !cpu_rw;
                item.address = cpu_phase ? cpu_physical_address(cpu_addr) : video_addr;
                item.write_byte = cpu_phase ? cpu_wdata : 8'd0;
                base = item.address & 24'hfffffc;
                index = (int'(item.address) >> 2) & (CACHE_LINE_COUNT - 1);
                item.needs_memory = !item.owner_cpu || item.write_access ||
                    !shadow_valid[item.instruction][index] || shadow_word[item.instruction][index] != base;
                item.tick = ticks;
                if (item.owner_cpu && item.write_access) begin
                    shadow_valid[0][index] = 0;
                    shadow_valid[1][index] = 0;
                end
                item.value = {expected_byte(base+24'd3), expected_byte(base+24'd2),
                              expected_byte(base+24'd1), expected_byte(base)};
                responses.push_back(item);
                phase_dispatched = 0;
                phase_had_active = 0;
                read_capture_tick = -1;
                if (item.needs_memory) expected_dispatches++;
                accepted++;
            end
            if (dut.dispatch) begin
                if (!ready || responses.size() != 1 || phase_dispatched)
                    $fatal(1, "MMU duplicate/unowned dispatch");
                item = responses[0];
                if (!item.needs_memory) $fatal(1, "MMU issued SDRAM access for CPU cache hit");
                if (dut.active_address != item.address || dut.active_cpu != item.owner_cpu ||
                    dut.active_instruction != item.instruction ||
                    dut.active_write != item.write_access || dut.bridge_read == item.write_access ||
                    dut.bridge_address != (item.owner_cpu && !item.write_access ?
                        (item.address & 24'hfffffc) : item.address) ||
                    (item.write_access && dut.bridge_wdata != item.write_byte))
                    $fatal(1, "MMU lost captured phase payload");
                phase_dispatched = 1;
                dispatched++;
            end
            if (dut.hit_refresh_event) begin
                if (responses.size() != 1 || !responses[0].owner_cpu ||
                    responses[0].write_access || responses[0].needs_memory)
                    $fatal(1, "MMU refresh was not triggered by a CPU cache hit");
                hit_refresh_events++;
            end
            if (dut.cache_responses[!dut.active_instruction] ||
                (dut.cache_responses != 0 && !dut.cpu_memory) ||
                dut.cache_reads[!dut.active_instruction] || dut.cache_writes[1])
                $fatal(1, "MMU cache response/request escaped its captured owner");
            if (refresh_req && refresh_request_ready) begin
                accepted_refresh++;
                total_hit_refreshes++;
            end
            if (refresh_req && !refresh_request_ready) blocked_refresh_cycles++;
        end
        #0.002;
        if (reset_n) begin
            if (max_gap > worst_refresh_gap) worst_refresh_gap = max_gap;
            if (expected_active && access_close_tick != 0 && ticks >= access_close_tick)
                expected_active = 0;
            case ({cs, ras, cas, we})
                4'b0011: begin
                    if (expected_active) $fatal(1, "overlapping SDRAM ACTIVE operations");
                    expected_active = 1;
                    access_close_tick = 0;
                end
                4'b0010: begin
                    if (ready) begin
                        if (!expected_active) $fatal(1, "runtime PRECHARGE without ACTIVE");
                        access_close_tick = ticks + PRECHARGE_RECOVERY_CYCLES + 1;
                    end
                end
                4'b0001: begin
                    if (expected_active) $fatal(1, "refresh during active read/write");
                    if (ready && refresh_seen && int'((ticks - last_refresh_tick) * 2.0 * HALF_NS) >
                        debug_max_refresh_gap_ns)
                        debug_max_refresh_gap_ns = int'((ticks - last_refresh_tick) * 2.0 * HALF_NS);
                    last_refresh_tick = ticks;
                    refresh_seen = 1;
                    refresh_end_tick = ticks + REFRESH_RECOVERY_CYCLES + int'(ready);
                end
                4'b0101, 4'b0100: begin
                    if (!expected_active) $fatal(1, "SDRAM READ/WRITE without active debug window");
                end
                default: begin end
            endcase
            if (debug_active != expected_active || debug_refresh != (ticks < refresh_end_tick))
                $fatal(1, "debug timing tick=%0d command=%b active=%b expected=%b refresh=%b end=%0d close=%0d",
                    ticks, {cs, ras, cas, we}, debug_active, expected_active,
                    debug_refresh, refresh_end_tick, access_close_tick);
            if (debug_active && debug_refresh) $fatal(1, "debug active/refresh overlap");
            if (ready && (!refresh_seen || ticks - last_refresh_tick > REFRESH_LIMIT_CYCLES))
                $fatal(1, "DEBUG_refresh exceeded SDRAM refresh deadline");
            // Early CPU response and physical closure are separate.
            // The existing pin-derived timing monitor remains active.
            if (cpu_read_draining) begin
                if (phase_ready || dut.dispatch || cpu_done || video_valid)
                    $fatal(1, "CPU read tail accepted or repeated a response");
                if (!debug_active) cpu_read_draining = 0;
            end else if (debug_active) begin
                if (responses.size() != 1 || !responses[0].needs_memory)
                    $fatal(1, "DEBUG_active asserted without a cache miss/write/video read");
                phase_had_active = 1;
            end
            if (dut.controller_read_captured) begin
                if (responses.size() != 1 || responses[0].write_access ||
                    !responses[0].needs_memory || !debug_active ||
                    dut.controller_rdata != responses[0].value ||
                    read_capture_tick != -1)
                    $fatal(1, "unexpected captured SDRAM data");
                read_capture_tick = ticks;
            end
            if (debug_active && !previous_debug_active) debug_active_starts++;
            if (ready && debug_refresh && !previous_debug_refresh) begin
                debug_refresh_starts++;
                if (accepted_refresh == completed_refresh) backup_refreshes++;
            end
            if (cpu_done && video_valid) $fatal(1, "MMU response broadcast to both owners");
            if (cpu_valid && !cpu_done) $fatal(1, "MMU CPU data without completion");
            if ((cpu_done && previous_cpu_done) || (video_valid && previous_video_valid))
                $fatal(1, "MMU stretched response pulse");
            if (cpu_done || video_valid) begin
                if (responses.size() != 1)
                    $fatal(1, "MMU unsolicited response");
                item = responses.pop_front();
                if (dut.active_address != item.address)
                    $fatal(1, "MMU lost captured physical response address");
                if (dut.active_instruction != item.instruction)
                    $fatal(1, "MMU lost captured instruction/data selection");
                if (phase_dispatched != item.needs_memory || dispatched != expected_dispatches)
                    $fatal(1, "MMU cache hit/miss dispatch count mismatch");
                if (phase_had_active != item.needs_memory)
                    $fatal(1, "DEBUG_active disagrees with expected hit/miss operation");
                if (item.owner_cpu) begin
                    if (!cpu_done || cpu_valid == item.write_access)
                        $fatal(1, "MMU incorrect CPU response qualification");
                    if (item.write_access) reference_bytes[int'(item.address)] = item.write_byte;
                    else if (cpu_rdata != item.value[8*int'(item.address[1:0]) +: 8])
                        $fatal(1, "MMU CPU lane address=%h got=%02h word=%08h",
                            item.address, cpu_rdata, item.value);
                    if (!item.write_access) begin
                        index = (int'(item.address) >> 2) & (CACHE_LINE_COUNT - 1);
                        shadow_valid[item.instruction][index] = 1;
                        shadow_word[item.instruction][index] = item.address & 24'hfffffc;
                        if (item.needs_memory) begin
                            if (read_capture_tick < 0 || ticks-read_capture_tick != 2 ||
                                !debug_active || phase_ready)
                                $fatal(1, "CPU miss did not respond at capture+2 before closure");
                            cpu_read_draining = 1;
                            early_cpu_reads++;
                            if (item.instruction) instruction_misses++;
                            else data_misses++;
                        end
                        if (!item.needs_memory) begin
                            if (ticks - item.tick != 2)
                                $fatal(1, "MMU cached CPU response did not take two clocks");
                            if (debug_active || !debug_refresh)
                                $fatal(1, "cache hit did not return data during refresh without ACTIVE");
                            debug_hit_refreshes++;
                            cpu_hits++;
                            total_cpu_hits++;
                            if (item.instruction) instruction_hits++;
                            else data_hits++;
                        end
                    end
                    cpu_completed++;
                end else begin
                    if (!video_valid || video_rdata != item.value)
                        $fatal(1, "MMU video address=%h got=%08h expected=%08h",
                            item.address, video_rdata, item.value);
                    video_completed++;
                end
                completed++;
                total_completed++;
            end
            if (!cpu_valid && cpu_rdata != previous_cpu_data)
                $fatal(1, "MMU changed CPU data without CPU read-valid");
            if (!video_valid && video_rdata != previous_video_data)
                $fatal(1, "MMU changed video data without video read-valid");
            if (phase_ready && (!ready || responses.size() != 0))
                $fatal(1, "MMU phase-ready before transaction completion");
            if (refresh_done && (previous_refresh_done || completed_refresh == accepted_refresh ||
                dut.controller.BRIDGE_done || dut.controller.BRIDGE_rdata_valid))
                $fatal(1, "MMU incorrect refresh completion");
            if (refresh_done) completed_refresh++;
            if (hit_refresh_events != cpu_hits || accepted_refresh > cpu_hits)
                $fatal(1, "MMU repeated or missing cache-hit refresh event");
            previous_cpu_done = cpu_done;
            previous_video_valid = video_valid;
            previous_refresh_done = refresh_done;
            previous_cpu_data = cpu_rdata;
            previous_video_data = video_rdata;
            previous_debug_refresh = debug_refresh;
            previous_debug_active = debug_active;
        end
    end

    task automatic restart;
        @(negedge clk);
        reset_n = 0; cpu_phase = 0; cpu_m1 = 0;
        repeat (4) @(negedge clk);
        if (dut.hit_refresh_pending || refresh_req || debug_refresh || debug_active)
            $fatal(1, "MMU pending refresh survived reset");
        reset_n = 1;
    endtask

    task automatic run_phase(input bit owner_cpu,
        input bit [23:0] address, input bit write_access, input bit [7:0] value,
        input bit instruction = 0);
        integer target;
        @(negedge clk);
        while (!phase_ready) @(negedge clk);
        if (owner_cpu == cpu_phase) $fatal(1, "test did not alternate phases");
        target = completed + 1;
        cpu_phase = owner_cpu;
        cpu_addr = owner_cpu ? address : 24'hfefefc;
        video_addr = owner_cpu ? 24'hdfdfdc : address;
        cpu_rw = !write_access;
        cpu_m1 = instruction;
        cpu_wdata = value;
        @(negedge clk);
        cpu_addr = 24'hbadbad; video_addr = 24'hdecafe;
        cpu_wdata = 8'hff; cpu_rw = write_access;
        cpu_m1 = !instruction;
        repeat (PHASE_TICKS - 1) @(negedge clk);
        if (!phase_ready) stretched_phases++;
        while (!phase_ready) @(negedge clk);
        if (completed != target || phase_overrun)
            $fatal(1, "MMU phase access count/overrun error");
    endtask

    initial begin
        #5_000_000;
        $fatal(1, "MMU test timed out");
    end

    initial begin : tests
        integer held_count, target_cpu, target_video, refreshes_before, blocked_before, hits_before;
        bit [23:0] random_address;
        bit [23:0] region_base, logical_address, physical_address;
        bit [7:0] written_byte;
        restart();
        repeat (8) begin
            @(negedge clk);
            cpu_phase = !cpu_phase;
        end
        if (accepted != 0 || dispatched != 0 || cpu_done || video_valid || phase_ready || phase_overrun)
            $fatal(1, "MMU performed access during initialization");
        cpu_phase = 0;
        wait (phase_ready);
        @(negedge clk);
        if (completed != 1 || video_completed != 1 || cpu_completed != 0)
            $fatal(1, "MMU did not perform the initial video phase");
        // Conflicting instruction/data words coexist; each cache allocates independently.
        for (int iteration = 0; iteration < 3; iteration++) begin
            run_phase(1, SPLIT_WORD, 0, 0, 1);
            run_phase(0, SPLIT_WORD, 0, 0);
            run_phase(1, SPLIT_CONFLICT, 0, 0, 0);
            run_phase(0, SPLIT_CONFLICT, 0, 0);
        end
        run_phase(1, SPLIT_WORD, 0, 0, 0);
        run_phase(0, SPLIT_WORD, 0, 0);
        run_phase(1, SPLIT_WORD, 0, 0, 1);
        run_phase(0, SPLIT_WORD, 0, 0);
        // A byte write invalidates both copies, regardless of m1 or byte lane.
        for (int lane = 0; lane < 4; lane++) begin
            run_phase(1, SPLIT_WORD + 24'(lane), 1, 8'hb0 + 8'(lane), 1'(lane));
            run_phase(0, SPLIT_WORD, 0, 0);
            for (int cache_number = 0; cache_number < 2; cache_number++) begin
                run_phase(1, SPLIT_WORD + 24'(lane), 0, 0, 1'(cache_number));
                run_phase(0, SPLIT_WORD, 0, 0);
                run_phase(1, SPLIT_WORD + 24'(lane), 0, 0, 1'(cache_number));
                run_phase(0, SPLIT_WORD, 0, 0);
            end
        end
        // A different-tag write still clears both indexed lines; other indices survive.
        for (int cache_number = 0; cache_number < 2; cache_number++) begin
            run_phase(1, SPLIT_WORD + 24'd4, 0, 0, 1'(cache_number));
            run_phase(0, SPLIT_WORD, 0, 0);
        end
        run_phase(1, SPLIT_CONFLICT, 1, 8'h5e, 1);
        run_phase(0, SPLIT_CONFLICT, 0, 0);
        for (int cache_number = 0; cache_number < 2; cache_number++) begin
            run_phase(1, SPLIT_WORD + 24'd4, 0, 0, 1'(cache_number));
            run_phase(0, SPLIT_WORD, 0, 0);
            run_phase(1, SPLIT_WORD, 0, 0, 1'(cache_number));
            run_phase(0, SPLIT_WORD, 0, 0);
        end
        for (int bank = 0; bank < 4; bank++) begin
            for (int lane = 0; lane < 4; lane++) begin
                run_phase(1, (24'(bank)<<22)|24'h001ffc|24'(lane), 1,
                    8'h80+8'(bank*4+lane));
                run_phase(0, (24'(bank)<<22)|24'h001ffc|24'(lane), 0, 0);
            end
            for (int lane = 0; lane < 4; lane++) begin
                run_phase(1, (24'(bank)<<22)|24'h001ffc|24'(lane), 0, 0);
                run_phase(0, 24'h002000+24'(bank*4+lane), 0, 0);
            end
        end
        held_count = accepted;
        repeat (PHASE_TICKS * 3) @(negedge clk);
        if (accepted != held_count || completed != held_count)
            $fatal(1, "MMU repeated access while phase held");
        run_phase(1, CACHE_WORD, 0, 0);
        run_phase(0, CONFLICT_WORD, 0, 0);
        run_phase(1, CACHE_WORD + 24'd1, 0, 0);
        run_phase(0, CONFLICT_WORD, 0, 0);
        run_phase(1, CONFLICT_WORD + 24'd2, 1, 8'h67);
        run_phase(0, CACHE_WORD, 0, 0);
        run_phase(1, CACHE_WORD, 0, 0);
        run_phase(0, CONFLICT_WORD, 0, 0);
        run_phase(1, CONFLICT_WORD, 0, 0);
        run_phase(0, CACHE_WORD, 0, 0);
        run_phase(1, CACHE_WORD, 0, 0);
        run_phase(0, CONFLICT_WORD, 0, 0);
        run_phase(1, CACHE_WORD + 24'd3, 0, 0);
        run_phase(0, CACHE_WORD, 0, 0);
        run_phase(1, 24'h123456, 1, 8'h99);
        run_phase(0, 24'h123456, 0, 0);
        run_phase(1, 24'h123457, 0, 0);
        run_phase(0, 24'h123457, 0, 0);
        for (int request_number = 0; request_number < 80; request_number++) begin
            random_address = 24'($urandom);
            run_phase(1, random_address, (request_number % 3 == 0), 8'($urandom), 1'($urandom));
            run_phase(0, random_address, 0, 0);
        end
        for (int region_number = 0; region_number < 16; region_number++) begin
            region_base = 24'(region_number) << 20;
            if (region_number == 0) begin
            run_phase(1, region_base | 24'h000400, 1, 8'h10 + 8'(region_number));
            run_phase(0, region_base | 24'h000800, 0, 0);
            run_phase(1, region_base | 24'h010400, 1, 8'h40 + 8'(region_number));
            run_phase(0, region_base | 24'h000800, 0, 0);
            run_phase(1, region_base | 24'h000401, 1, 8'h80 + 8'(region_number));
            run_phase(0, region_base | 24'h000800, 0, 0);
            run_phase(1, region_base | 24'h010401, 1, 8'hc0 + 8'(region_number));
            run_phase(0, region_base | 24'h000800, 0, 0);
            if (video_rdata != {8'h80 + 8'(region_number), 8'hc0 + 8'(region_number),
                                8'h10 + 8'(region_number), 8'h40 + 8'(region_number)})
                $fatal(1, "MMU MAIN/AUX packing failed in region %0d", region_number);
            hits_before = cpu_hits;
            run_phase(1, region_base | 24'h000400, 0, 0);
            run_phase(0, region_base | 24'h000800, 0, 0);
            run_phase(1, region_base | 24'h010400, 0, 0);
            run_phase(0, region_base | 24'h000800, 0, 0);
            run_phase(1, region_base | 24'h000401, 0, 0);
            run_phase(0, region_base | 24'h000800, 0, 0);
            run_phase(1, region_base | 24'h010401, 0, 0);
            run_phase(0, region_base | 24'h000800, 0, 0);
            if (cpu_hits != hits_before + 3)
                $fatal(1, "MMU MAIN/AUX bytes did not share one physical cache line");
            end
            for (int window_number = 0; window_number < 8; window_number++) begin
                for (int boundary_number = 0;
                     boundary_number < ((window_number == 0) ? 4 : 2); boundary_number++) begin
                    if (window_number == 0) begin
                        case (boundary_number)
                            0: begin logical_address = 24'h000000; physical_address = 24'h000001; end
                            1: begin logical_address = 24'h00ffff; physical_address = 24'h01ffff; end
                            2: begin logical_address = 24'h010000; physical_address = 24'h000000; end
                            3: begin logical_address = 24'h01ffff; physical_address = 24'h01fffe; end
                        endcase
                        logical_address |= region_base;
                        physical_address |= region_base;
                        if (region_number != 0) physical_address = logical_address;
                    end else begin
                        logical_address = region_base | (24'(window_number) << 17) |
                            ((boundary_number == 0) ? 24'd0 : 24'h01ffff);
                        physical_address = logical_address;
                    end
                    written_byte = 8'ha5 ^ 8'(region_number * 16 + window_number * 2 + boundary_number);
                    run_phase(1, logical_address, 1, written_byte);
                    run_phase(0, physical_address, 0, 0);
                    if (video_rdata[8*int'(physical_address[1:0]) +: 8] != written_byte)
                        $fatal(1, "MMU CPU mapping %h -> %h failed", logical_address, physical_address);
                    run_phase(1, logical_address, 0, 0);
                    run_phase(0, logical_address, 0, 0);
                end
            end
        end
        // Explicitly verify each Apple RAM bank's start/end and byte lanes.
        // Read the physical word through the generic bridge's raw video
        // port; the production VGA address generator cannot select these
        // extra banks. A CPU readback alone could miss a symmetric bad map.
        for (int bank_number = 0; bank_number < 17; bank_number++) begin
            for (int probe = 0; probe < 4; probe++) begin
                logical_address = (24'(bank_number) << 16) |
                    ((probe < 2) ? 24'(probe) : 24'(65532 + probe));
                physical_address = logical_address;
                if (bank_number < 2)
                    physical_address = 24'(2 * (int'(logical_address) % 65536) +
                                           (bank_number == 0 ? 1 : 0));
                written_byte = 8'(bank_number * 11 + probe * 37);
                run_phase(1, logical_address, 1, written_byte);
                run_phase(0, physical_address, 0, 0);
                if (video_rdata[8*int'(physical_address[1:0]) +: 8] != written_byte)
                    $fatal(1, "Apple bank %0d mapping %h -> %h failed",
                           bank_number, logical_address, physical_address);
                run_phase(1, logical_address, 0, 0);
                run_phase(0, physical_address, 0, 0);
            end
        end
        @(negedge clk);
        while (completed_refresh != accepted_refresh) @(negedge clk);
        if (accepted_refresh != cpu_hits || dut.hit_refresh_pending)
            $fatal(1, "MMU did not refresh once for each cache hit");
        run_phase(1, CACHE_WORD, 1, 8'h32);
        run_phase(0, CONFLICT_WORD, 0, 0);
        hits_before = cpu_hits;
        refreshes_before = debug_refresh_starts;
        for (int miss_number = 0; miss_number < 16; miss_number++) begin
            run_phase(1, (miss_number % 2 == 0) ? CACHE_WORD : CONFLICT_WORD, 0, 0);
            run_phase(0, CACHE_WORD, 0, 0);
        end
        if (cpu_hits != hits_before || debug_refresh_starts <= refreshes_before || backup_refreshes == 0)
            $fatal(1, "DEBUG_refresh did not show timeout refresh during sustained cache misses");
        refreshes_before = debug_refresh_starts;
        repeat (CLOCK_HZ / 100000) @(negedge clk);
        if (debug_refresh_starts <= refreshes_before || cpu_hits != hits_before)
            $fatal(1, "SDRAM backup refresh stopped without cache hits");
        if (phase_overrun || refreshes < 3 || max_gap > REFI_NS)
            $fatal(1, "MMU phase/refresh stress failed");
        if (cpu_hits == 0) $fatal(1, "MMU never exercised CPU cache hit");

        run_phase(1, CACHE_WORD, 1, 8'h47);
        run_phase(0, CONFLICT_WORD, 0, 0);
        run_phase(1, CACHE_WORD, 0, 0);
        run_phase(0, CONFLICT_WORD, 0, 0);
        blocked_before = blocked_refresh_cycles;
        wait (debug_refresh);
        run_phase(1, CACHE_WORD, 0, 0);
        if (blocked_refresh_cycles == blocked_before || accepted_refresh != cpu_hits ||
            completed_refresh != accepted_refresh || dut.hit_refresh_pending)
            $fatal(1, "cache-hit refresh was lost/repeated during backup refresh");
        run_phase(0, CONFLICT_WORD, 0, 0);

        // Keep both caches populated across the later coordinated reset.
        for (int cache_number = 0; cache_number < 2; cache_number++) begin
            run_phase(1, SPLIT_WORD, 0, 0, 1'(cache_number));
            run_phase(0, SPLIT_WORD, 0, 0);
        end
        run_phase(1, 24'h001ffd, 1, 8'h5a);
        run_phase(0, 24'h401ffc, 0, 0);
        @(negedge clk);
        target_cpu = cpu_completed + 1;
        target_video = video_completed + 1;
        cpu_phase = 1;
        cpu_addr = 24'h001ffd; cpu_rw = 1;
        video_addr = 24'h401ffc;
        wait (debug_active);
        @(negedge clk);
        cpu_phase = 0;
        cpu_addr = 24'hffffff;
        wait (cpu_completed == target_cpu && video_completed == target_video);
        wait (phase_ready);
        if (!phase_overrun) $fatal(1, "MMU early phase transition was not reported");

        // Reset during an instruction miss; both arrays must lose their validity.
        @(negedge clk);
        cpu_phase = 1; cpu_addr = 24'h880000; cpu_rw = 1; cpu_m1 = 1;
        wait (debug_active);
        restart();
        wait (phase_ready);
        if (phase_overrun) $fatal(1, "MMU overrun flag survived reset");
        for (int cache_number = 0; cache_number < 2; cache_number++) begin
            run_phase(1, SPLIT_WORD, 0, 0, 1'(cache_number));
            run_phase(0, SPLIT_WORD, 0, 0);
        end
        run_phase(1, 24'h801ffe, 0, 0);
        run_phase(0, 24'h801fff, 0, 0);
        if (completed != accepted || dispatched != expected_dispatches || responses.size() != 0)
            $fatal(1, "MMU operations not fully accounted for");
        if (debug_hit_refreshes != total_cpu_hits || debug_active_starts == 0 ||
            debug_max_refresh_gap_ns > REFI_NS)
            $fatal(1, "debug pin coverage or refresh deadline failed");
        if (early_cpu_reads == 0)
            $fatal(1, "no early CPU read completion exercised");
        $display("PASS early CPU reads=%0d (capture+2, independent physical close)", early_cpu_reads);
        if (instruction_hits == 0 || data_hits == 0 || instruction_misses == 0 || data_misses == 0)
            $fatal(1, "MMU did not exercise both instruction/data cache hit/miss paths");
        $display("PASS split caches instruction_hits=%0d data_hits=%0d instruction_misses=%0d data_misses=%0d",
            instruction_hits, data_hits, instruction_misses, data_misses);
        $display("PASS MMU %0d Hz CL=%0d REFI=%0d INDEX=%0d phase_completions=%0d hits=%0d hit_refreshes=%0d backup_refreshes=%0d blocked_refresh_cycles=%0d stretched=%0d max_refresh=%0d ns",
            CLOCK_HZ, CL, REFI_NS, CACHE_INDEX_BITS, total_completed,
            total_cpu_hits, total_hit_refreshes, backup_refreshes,
            blocked_refresh_cycles, stretched_phases, worst_refresh_gap);
        $display("PASS DEBUG %0d Hz INDEX=%0d active_windows=%0d hit_refresh_overlap=%0d runtime_refresh_windows=%0d max_debug_refresh_gap=%0d ns",
            CLOCK_HZ, CACHE_INDEX_BITS, debug_active_starts,
            debug_hit_refreshes, debug_refresh_starts, debug_max_refresh_gap_ns);
        $finish;
    end
endmodule

