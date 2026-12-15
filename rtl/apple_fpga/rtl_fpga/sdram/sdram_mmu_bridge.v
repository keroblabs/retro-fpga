module sdram_mmu_bridge #(
    parameter integer   CLOCK_HZ            = 100_700_000,
    parameter integer   POWERUP_DELAY_US    = 655,
    parameter integer   CAS_LATENCY         = 2,
    parameter integer   T_REFI_NS           = 7812,
    parameter integer   CACHE_INDEX_BITS    = 8,
    parameter integer   SPEED_GRADE         = 6
) (
    input wire          clk,
    input wire          reset_n,
    
    input wire          cpu_phase,
    input wire [23:0]   cpu_addr,
    input wire          cpu_sdram_n, // 0 = SDRAM; 1 = complete without a cache/memory access.
    input wire          cpu_rw,
    input wire          cpu_m1, // Active high: instruction read; writes always use data cache.
    input wire [7:0]    cpu_wdata,
    output reg [7:0]    cpu_rdata,
    output reg          cpu_rdata_valid,
    output reg          cpu_done,

    input wire [23:0]   video_addr,
    output reg [31:0]   video_rdata,
    output reg          video_rdata_valid,

    output wire         phase_ready,
    output reg          phase_overrun,

    inout wire [31:0]   SD_data,
    output wire [12:0]  SD_addr,
    output wire [3:0]   SD_dqm,
    output wire [1:0]   SD_ba,
    output wire         SD_cs,
    output wire         SD_we,
    output wire         SD_ras,
    output wire         SD_cas,
    output wire         SD_ready,
    output wire         SD_clk,
    output wire         SD_cke,

    output wire         DEBUG_refresh,
    output wire         DEBUG_active
);
    localparam [2:0] ST_IDLE = 3'd0, ST_ISSUE = 3'd1,
                     ST_WAIT = 3'd2, ST_CPU = 3'd3, ST_CPU_DRAIN = 3'd4;
    reg [2:0] state;
    reg                 phase_seen, 
                        sampled_phase, 
                        active_cpu, 
                        active_write,
                        active_instruction;
    reg [23:0]          active_address;
    wire [23:0]         cpu_physical_addr;
    wire                controller_ready, 
                        controller_done, 
                        controller_read_valid,
                        controller_read_captured;
    wire [31:0]         controller_rdata;
    // Read data is safe at registered DQ capture, before physical closure.
    // Writes retain the original completion contract.
    wire cache_memory_done = active_write ? controller_done : controller_read_captured;
    localparam integer  DATA_CACHE = 0, INSTRUCTION_CACHE = 1;
    wire [1:0]          cache_req_ready, cache_responses, cache_overflows, cache_hits;
    wire [31:0]         cache_response_data [0:1];
    wire [23:0]         cache_addresses [0:1];
    wire [7:0]          cache_write_data [0:1];
    wire [1:0]          cache_reads, cache_writes, _unused_cache_abort;
    wire                cache_ready, 
                        cache_done, 
                        cache_overflow, 
                        cache_hit;
    wire [31:0]         cache_rdata;
    wire [23:0]         cache_mem_addr;
    wire [7:0]          cache_mem_wdata;
    wire                cache_mem_rd, 
                        cache_mem_wr;
    wire                phase_changed           = !phase_seen || (cpu_phase != sampled_phase);
    wire                capture_phase           = reset_n && SD_ready && phase_changed &&
                                                         (state == ST_IDLE) && cache_ready;
    wire                cpu_memory              = reset_n && (state == ST_CPU) && active_cpu;
    wire                dispatch                = (reset_n && (state == ST_ISSUE) && controller_ready) ||
                                                  (cpu_memory && (cache_mem_rd || cache_mem_wr));
    wire [23:0]         bridge_address          = cpu_memory ? cache_mem_addr : active_address;
    wire [7:0]          bridge_wdata            = cpu_memory ? cache_mem_wdata : 8'd0;
    wire                bridge_read             = !cpu_memory || !cache_mem_wr;
    reg                 hit_refresh_pending;
    wire                hit_refresh_ready,
                        _unused_hit_refresh_done;
    wire                skipped_cpu_phase       = capture_phase && cpu_phase && cpu_sdram_n;
    // A deselected CPU slot provides the same refresh opportunity as a hit.
    wire                hit_refresh_event       = (cpu_memory && cache_done && cache_hit) ||
                                                  skipped_cpu_phase;
    wire                hit_refresh_req         = reset_n && (hit_refresh_pending || hit_refresh_event);
    wire                hit_refresh_accept      = hit_refresh_req && hit_refresh_ready;

    assign cache_ready = &cache_req_ready;
    assign cache_done = cache_responses[active_instruction];
    assign cache_overflow = |cache_overflows;
    assign cache_hit = cache_hits[active_instruction];
    assign cache_rdata = cache_response_data[active_instruction];
    assign cache_mem_addr = cache_addresses[active_instruction];
    assign cache_mem_wdata = cache_write_data[active_instruction];
    assign cache_mem_rd = cache_reads[active_instruction];
    assign cache_mem_wr = cache_writes[active_instruction];
    assign phase_ready = reset_n && SD_ready && phase_seen && !phase_changed &&
                         (state == ST_IDLE) && cache_ready;

    mmu_addr_shuffle cpu_address_map (
        .in_addr        (cpu_addr),
        .out_addr       (cpu_physical_addr)
    );

    // Both caches use translated physical addresses. Only the captured owner sees
    // memory readiness/completions; video and the other cache cannot refill it.
    genvar cache_id;
    generate for (cache_id = DATA_CACHE; cache_id <= INSTRUCTION_CACHE; cache_id = cache_id + 1) begin : cpu_caches
        direct_mapped_cache #(
            .ADDR_WIDTH     (24),
            .INDEX_BITS     (CACHE_INDEX_BITS),
            .PARALLEL_READS (0)
        ) cpu_cache (
            .clk            (clk),
            .reset_n        (reset_n),
            .cpu_addr       (cpu_physical_addr),
            .cpu_rd         (capture_phase && cpu_phase && !cpu_sdram_n && cpu_rw &&
                             (cpu_m1 == (cache_id == INSTRUCTION_CACHE))),
            .cpu_wr         (capture_phase && cpu_phase && !cpu_sdram_n && !cpu_rw && (cache_id == DATA_CACHE)),
            .cpu_invalidate (capture_phase && cpu_phase && !cpu_sdram_n && !cpu_rw && (cache_id == INSTRUCTION_CACHE)),
            .cpu_wdata      (cpu_wdata),
            .cpu_rdata      (cache_response_data[cache_id]),
            .cpu_req_ready  (cache_req_ready[cache_id]),
            .cpu_done       (cache_responses[cache_id]),
            .cpu_overflow   (cache_overflows[cache_id]),
            .cpu_hit        (cache_hits[cache_id]),
            .mem_addr       (cache_addresses[cache_id]),
            .mem_rd         (cache_reads[cache_id]),
            .mem_wr         (cache_writes[cache_id]),
            .mem_wdata      (cache_write_data[cache_id]),
            .mem_rdata      (controller_rdata),
            .mem_req_ready  (cpu_memory && (active_instruction == (cache_id == INSTRUCTION_CACHE)) && controller_ready),
            .mem_done       (cpu_memory && (active_instruction == (cache_id == INSTRUCTION_CACHE)) && cache_memory_done),
            .mem_rdata_valid(cpu_memory && (active_instruction == (cache_id == INSTRUCTION_CACHE)) && controller_read_captured),
            .mem_abort      (_unused_cache_abort[cache_id]),
            .mem_abort_ack  (1'b0),
            .mem_abort_late (1'b0)
        );
    end endgenerate

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) hit_refresh_pending <= 1'b0;
        else if (hit_refresh_accept) hit_refresh_pending <= 1'b0;
        else if (hit_refresh_event) hit_refresh_pending <= 1'b1;
    end

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            state               <= ST_IDLE;
            phase_seen          <= 1'b0;
            sampled_phase       <= 1'b0;
            active_cpu          <= 1'b0;
            active_write        <= 1'b0;
            active_instruction  <= 1'b0;
            active_address      <= 24'd0;
            cpu_rdata           <= 8'd0;
            cpu_rdata_valid     <= 1'b0;
            cpu_done            <= 1'b0;
            video_rdata         <= 32'd0;
            video_rdata_valid   <= 1'b0;
            phase_overrun       <= 1'b0;
        end else begin
            cpu_rdata_valid     <= 1'b0;
            cpu_done            <= 1'b0;
            video_rdata_valid   <= 1'b0;
            if (cache_overflow) phase_overrun <= 1'b1;

            if (SD_ready && phase_changed) begin
                if (capture_phase) begin
                    phase_seen          <= 1'b1;
                    sampled_phase       <= cpu_phase;
                    active_cpu          <= cpu_phase && !cpu_sdram_n;
                    active_write        <= cpu_phase && !cpu_rw;
                    active_instruction  <= cpu_phase && cpu_rw && cpu_m1;
                    active_address      <= cpu_phase ? cpu_physical_addr : video_addr;
                    if (skipped_cpu_phase) begin
                        // The VGA adapter still needs one completion per CPU
                        // phase, even when a peripheral or boot ROM owns it.
                        cpu_done <= 1'b1;
                        state    <= ST_IDLE;
                    end else begin
                        state <= cpu_phase ? ST_CPU : ST_ISSUE;
                    end
                end else if (state != ST_IDLE) begin
                    phase_overrun       <= 1'b1;
                end
            end

            case (state)
                ST_IDLE: begin end
                ST_ISSUE: begin
                    if (controller_ready) state <= ST_WAIT;
                end
                ST_WAIT: begin
                    if (controller_done) begin
                        state <= ST_IDLE;
                        if (controller_read_valid) begin
                            video_rdata         <= controller_rdata;
                            video_rdata_valid   <= 1'b1;
                        end
                    end
                end
                ST_CPU: begin
                    if (cache_done) begin
                        // Keep ownership until physical bank closure after a read miss.
                        // Capture-to-close is >=3 edges even at minimum tRP;
                        // cache + bridge response needs two edges.
                        state <= (!active_write && !cache_hit) ?
                                 ST_CPU_DRAIN : ST_IDLE;
                        cpu_done    <= 1'b1;
                        if (!active_write) begin
                            cpu_rdata_valid     <= 1'b1;
                            case (active_address[1:0])
                                2'd0: cpu_rdata <= cache_rdata[7:0];
                                2'd1: cpu_rdata <= cache_rdata[15:8];
                                2'd2: cpu_rdata <= cache_rdata[23:16];
                                2'd3: cpu_rdata <= cache_rdata[31:24];
                            endcase
                        end
                    end
                end
                ST_CPU_DRAIN: begin
                    if (controller_done) state <= ST_IDLE;
                end
                default: begin
                    state           <= ST_IDLE;
                    phase_seen      <= 1'b0;
                    phase_overrun   <= 1'b1;
                end
            endcase
        end
    end

    sdram_block #
    (
        .CLOCK_HZ         (CLOCK_HZ),
        .SPEED_GRADE      (SPEED_GRADE),
        .POWERUP_DELAY_US (POWERUP_DELAY_US),
        .CAS_LATENCY      (CAS_LATENCY),
        .T_REFI_NS        (T_REFI_NS)
    ) controller (
        .clk                     (clk),
        .reset_n                 (reset_n),
        .BRIDGE_address          (bridge_address),
        .BRIDGE_req              (dispatch),
        .BRIDGE_req_ready        (controller_ready),
        .BRIDGE_rw               (bridge_read),
        .BRIDGE_wdata            (bridge_wdata),
        .BRIDGE_rdata            (controller_rdata),
        .BRIDGE_rdata_valid      (controller_read_valid),
        .BRIDGE_read_captured    (controller_read_captured),
        .BRIDGE_done             (controller_done),
        .BRIDGE_refresh_req      (hit_refresh_req),
        .BRIDGE_refresh_req_ready(hit_refresh_ready),
        .BRIDGE_refresh_done     (_unused_hit_refresh_done),
        .SD_data                 (SD_data),
        .SD_addr                 (SD_addr),
        .SD_dqm                  (SD_dqm),
        .SD_ba                   (SD_ba),
        .SD_cs                   (SD_cs),
        .SD_we                   (SD_we),
        .SD_ras                  (SD_ras),
        .SD_cas                  (SD_cas),
        .SD_ready                (SD_ready),
        .SD_clk                  (SD_clk),
        .SD_cke                  (SD_cke),
        .DEBUG_refresh           (DEBUG_refresh),
        .DEBUG_active            (DEBUG_active)
    );

endmodule
