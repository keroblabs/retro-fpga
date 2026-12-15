// Apple II SDRAM controller: two parallel W9825G6KH x16 chips, 32-bit DQ.
//
// CLOCK_HZ defaults to 100_700_000. Set it to match the actual input clock;
// initialization, command waits and refresh are derived from that frequency.
// Defaults cover W9825G6KH -6/-6I/-6J/-6L at CAS 2. SPEED_GRADE is 5, 6 or 75.
// tWR is TWO CLOCKS. T_REFI_NS=7812 covers the 64 ms/8192 refresh profile;
// -6J above 85 C requires T_REFI_NS <= 1953 (16 ms/8192).
//
// Clock contract: SD_clk has the SAME phase as clk. SDRAM samples registered
// commands on the next rising edge. The 32-bit word is captured CL+2 controller
// periods after READ launch, giving a full period for chip/board/input delay.
// Do not invert SD_clk without redesigning capture timing and constraints.
// Use the board's dedicated clock-output/I/O resources and sdram_timing.sdc
// for hardware implementation. reset_n must stay low until power/clk are stable
// and must be released synchronously to clk. Reset cancels queued/inflight work.
//
// Reads return an ALIGNED four-byte line in ONE transfer (mode burst length 1).
// Reads ignore BRIDGE_address[1:0]. Writes use one 8-bit byte at BRIDGE_address;
// bits [1:0] select one of four physical byte lanes. DQM is active-high masking
// (1 masks); the other three bytes are preserved. Chip 0 uses DQ[15:0]/DQM[1:0],
// chip 1 uses DQ[31:16]/DQM[3:2]; both share address/clock/control signals.
//
// Request contract: one transfer per assertion of BRIDGE_req. Capture occurs
// on BRIDGE_req && BRIDGE_req_ready. A held request is accepted once, including
// if it first arrives while the queue is full; deassert it before another one.
// Pulses must observe BRIDGE_req_ready. Two requests can queue during init,
// another access, or refresh. SD_ready means initialized, not request-ready.
// BRIDGE_done pulses once per completed accepted read/write. Read-valid pulses
// with read completion only. Refresh never produces BRIDGE_done/read-valid.
//
// External refresh: capture BRIDGE_refresh_req && BRIDGE_refresh_req_ready.
// One refresh per assertion; hold until accepted and deassert before another.
// A pending refresh takes priority at the next idle boundary. Readiness stays
// low during initialization and while a refresh is pending/inflight.
// BRIDGE_refresh_done pulses after the requested refresh's recovery time.
// Each refresh resets the internal timer, which remains a timeout fallback.
//
// Closed-page operation: explicit PRECHARGE ALL after each access, then tRP.
// Refresh has priority at every idle boundary, with timeout margin covering
// the longest access. DQ is driven through the WRITE sampling/hold window only.
//
// The 24-bit byte interface exposes 16 MiB of the pair's physical 64 MiB:
// bank=address[23:22], row={2'b00,address[21:11]}, column=address[10:2].
// All 512 columns and four banks are used, with 2048 of 8192 rows per bank.
// Expanding capacity needs a wider client/cache address and a new mapping.
// This file uses Verilog-2005, including $clog2; SystemVerilog is not required.
module sdram_block #(
    parameter integer CLOCK_HZ = 100_700_000,
    parameter integer SPEED_GRADE = 6,
    parameter integer POWERUP_DELAY_US = 655,
    parameter integer INIT_REFRESH_COUNT = 8,
    parameter integer TIMING_GUARD_CYCLES = 1, // margin beyond time minima
    parameter integer T_RCD_NS = (SPEED_GRADE == 75) ? 20 : ((SPEED_GRADE == 5) ? 15 : 18),
    parameter integer T_RP_NS = (SPEED_GRADE == 75) ? 20 : ((SPEED_GRADE == 5) ? 15 : 18),
    parameter integer T_RAS_NS = (SPEED_GRADE == 75) ? 45 : ((SPEED_GRADE == 5) ? 40 : 42),
    parameter integer T_RC_NS = (SPEED_GRADE == 75) ? 65 : ((SPEED_GRADE == 5) ? 55 : 60),
    parameter integer T_RFC_NS = T_RC_NS, // Winbond refresh/active command period
    parameter integer T_WR_CYCLES = 2, // Winbond tWR is specified in clocks
    parameter integer T_WR_NS = 0, // optional additional bound for other chips
    parameter integer T_MRD_CYCLES = 2,
    parameter integer T_REFI_NS = 7812, // floor(64 ms / 8192)
    parameter integer CAS_LATENCY = 2,
    parameter integer REQUEST_DEPTH = 2
) (
    input wire          clk, // configure CLOCK_HZ for the actual board frequency
    input wire          reset_n,

    output wire         SD_clk,
    output reg          SD_cke,
    inout wire [31:0]   SD_data,
    output reg [12:0]   SD_addr,
    output reg [3:0]    SD_dqm,
    output reg [1:0]    SD_ba,
    output wire         SD_cs,
    output wire         SD_we,
    output wire         SD_ras,
    output wire         SD_cas,
    output reg          SD_ready,
    output wire         DEBUG_refresh,
    output wire         DEBUG_active,

    input wire [23:0]   BRIDGE_address,
    output reg [31:0]   BRIDGE_rdata,
    output reg          BRIDGE_rdata_valid,
    // Registered DQ capture, independent of later physical closure.
    output reg          BRIDGE_read_captured,
    input wire [7:0]    BRIDGE_wdata,
    input wire          BRIDGE_rw, // 1=read, 0=write; stable until accepted
    input wire          BRIDGE_req,
    output reg          BRIDGE_done,
    output wire         BRIDGE_req_ready,
    input wire          BRIDGE_refresh_req,
    output wire         BRIDGE_refresh_req_ready,
    output reg          BRIDGE_refresh_done
);
    // These functions run only during elaboration. Verilator 5.045 retains
    // folded function symbols and reports them as unused/undriven hardware.
    // Limit that workaround to the constant functions, not the controller.
    /* verilator lint_off UNUSEDSIGNAL */
    /* verilator lint_off UNDRIVEN */
    function automatic integer maximum;
        input integer a, b;
        begin maximum = (a > b) ? a : b; end
    endfunction

    // Use 64-bit arithmetic before multiplication to avoid elaboration overflow.
    function automatic integer cycles_for_ns;
        input integer delay_ns;
        reg [63:0] value;
        begin
            value = {32'd0, delay_ns[31:0]};
            value = value * {32'd0, CLOCK_HZ[31:0]};
            value = (value + 64'd999_999_999) / 64'd1_000_000_000;
            cycles_for_ns = maximum(1, value[31:0]);
        end
    endfunction

    function automatic integer cycles_for_us;
        input integer delay_us;
        reg [63:0] value;
        begin
            value = {32'd0, delay_us[31:0]};
            value = value * {32'd0, CLOCK_HZ[31:0]};
            value = (value + 64'd999_999) / 64'd1_000_000;
            cycles_for_us = maximum(1, value[31:0]);
        end
    endfunction

    function automatic integer refresh_cycles;
        input integer interval_ns;
        reg [63:0] value;
        begin
            value = {32'd0, interval_ns[31:0]};
            value = value * {32'd0, CLOCK_HZ[31:0]};
            value = value / 64'd1_000_000_000;
            refresh_cycles = value[31:0];
        end
    endfunction

    /* verilator lint_on UNDRIVEN */
    /* verilator lint_on UNUSEDSIGNAL */
    localparam integer N_POWERUP = cycles_for_us(POWERUP_DELAY_US);
    localparam integer N_RCD = cycles_for_ns(T_RCD_NS) + TIMING_GUARD_CYCLES;
    localparam integer N_RP = cycles_for_ns(T_RP_NS) + TIMING_GUARD_CYCLES;
    localparam integer N_RAS = cycles_for_ns(T_RAS_NS) + TIMING_GUARD_CYCLES;
    localparam integer N_RC = cycles_for_ns(T_RC_NS) + TIMING_GUARD_CYCLES;
    localparam integer N_RFC = cycles_for_ns(T_RFC_NS) + TIMING_GUARD_CYCLES;
    localparam integer N_WR = maximum(T_WR_CYCLES, cycles_for_ns(T_WR_NS));
    // Bound ACT launch through completion and the next refresh launch. The
    // row wait also protects tRC for parts whose tRC exceeds tRAS+tRP.
    localparam integer N_ROW = maximum(N_RAS, maximum(1, N_RC - N_RP));
    localparam integer MAX_READ_BUSY = maximum(N_RCD + CAS_LATENCY + 3,
                                               N_ROW + 1) + N_RP + 2;
    localparam integer MAX_WRITE_BUSY = maximum(N_RCD + N_WR + 1,
                                                N_ROW + 1) + N_RP + 2;
    localparam integer MAX_BUSY = maximum(MAX_READ_BUSY, MAX_WRITE_BUSY);
    localparam integer REFRESH_LIMIT = refresh_cycles(T_REFI_NS);
    localparam integer REFRESH_INTERVAL = REFRESH_LIMIT - MAX_BUSY - 2;
    localparam integer PTR_WIDTH = maximum(1, $clog2(REQUEST_DEPTH));
    localparam integer COUNT_WIDTH = maximum(1, $clog2(REQUEST_DEPTH + 1));
    localparam integer POWER_WIDTH = maximum(1, $clog2(N_POWERUP + 1));
    localparam integer WAIT_WIDTH = maximum(1, $clog2(maximum(N_RFC,
        maximum(N_RCD, maximum(N_RP, maximum(N_WR,
        maximum(T_MRD_CYCLES, CAS_LATENCY + 1))))) + 1));
    localparam integer ROW_WIDTH = maximum(1, $clog2(N_ROW + 1));
    localparam integer REFRESH_WIDTH = maximum(1, $clog2(maximum(2, REFRESH_LIMIT + 1)));
    localparam integer INIT_REF_WIDTH = maximum(1, $clog2(INIT_REFRESH_COUNT));
    localparam integer LAST_SLOT = REQUEST_DEPTH - 1;
    localparam integer WAIT_RP_INIT = N_RP - 1;
    localparam integer WAIT_RFC_INIT = N_RFC - 1;
    localparam integer WAIT_MRD_INIT = T_MRD_CYCLES - 1;
    localparam integer WAIT_RCD_INIT = N_RCD - 1;
    localparam integer WAIT_READ_INIT = CAS_LATENCY + 1;
    localparam integer INIT_REMAINING = INIT_REFRESH_COUNT - 1;
    localparam integer REFRESH_THRESHOLD = REFRESH_INTERVAL - 1;

    localparam [3:0] CMD_INHIBIT = 4'b1111, CMD_NOP = 4'b0111,
                     CMD_ACTIVE = 4'b0011, CMD_READ = 4'b0101,
                     CMD_WRITE = 4'b0100, CMD_PRECHARGE = 4'b0010,
                     CMD_REFRESH = 4'b0001, CMD_MODE = 4'b0000;
    localparam [12:0] MODE = {3'b000, 1'b1, 2'b00,
                              CAS_LATENCY[2:0], 1'b0, 3'b000}; // BL=1, single writes
    localparam [3:0] ST_POWERUP = 4'd0, ST_INIT_RP = 4'd1,
                     ST_INIT_REFRESH = 4'd2, ST_INIT_MODE = 4'd3,
                     ST_IDLE = 4'd4, ST_RCD = 4'd5, ST_READ_WAIT = 4'd6,
                     ST_READ_CLOSE = 4'd7, ST_WRITE_WAIT = 4'd8,
                     ST_PRECHARGE_WAIT = 4'd9, ST_REFRESH_WAIT = 4'd10;

    reg [3:0] state, sd_cmd;
    reg [POWER_WIDTH-1:0] power_count;
    reg [WAIT_WIDTH-1:0] wait_count;
    reg [ROW_WIDTH-1:0] row_count;
    reg [REFRESH_WIDTH-1:0] refresh_count;
    reg [INIT_REF_WIDTH-1:0] init_refresh_remaining;
    reg refresh_tracking;
    reg refresh_pending, refresh_request_armed;
    reg [31:0] sd_data_out;
    reg [7:0] active_wdata;
    reg [8:0] active_column;
    reg [3:0] active_wstrb;
    reg active_write, oe_write, write_hold;

    reg [23:0] queue_address [0:REQUEST_DEPTH-1];
    reg [7:0] queue_wdata [0:REQUEST_DEPTH-1];
    reg queue_write [0:REQUEST_DEPTH-1];
    reg [PTR_WIDTH-1:0] read_ptr, write_ptr;
    reg [COUNT_WIDTH-1:0] queue_count;
    reg request_armed;
    wire refresh_due = refresh_tracking &&
        (refresh_count >= REFRESH_THRESHOLD[REFRESH_WIDTH-1:0]);
    wire accept_refresh = BRIDGE_refresh_req && BRIDGE_refresh_req_ready;
    wire refresh_requested = refresh_pending || accept_refresh;
    wire dequeue = reset_n && SD_ready && (state == ST_IDLE) &&
                   !refresh_due && !refresh_requested && (queue_count != 0);
    wire enqueue = BRIDGE_req && BRIDGE_req_ready;

    assign BRIDGE_req_ready = reset_n && request_armed &&
        ((queue_count < REQUEST_DEPTH[COUNT_WIDTH-1:0]) || dequeue);
    assign BRIDGE_refresh_req_ready = reset_n && SD_ready &&
        refresh_request_armed && !refresh_pending && (state != ST_REFRESH_WAIT);
    assign DEBUG_refresh = reset_n &&
        ((state == ST_INIT_REFRESH) || (state == ST_REFRESH_WAIT));
    assign DEBUG_active = reset_n &&
        ((state == ST_RCD) || (state == ST_READ_WAIT) ||
         (state == ST_READ_CLOSE) ||
         (state == ST_WRITE_WAIT) || (state == ST_PRECHARGE_WAIT));
    assign SD_data = oe_write ? sd_data_out : 32'bz;
    assign {SD_cs, SD_ras, SD_cas, SD_we} = sd_cmd;
    // Replace clock forwarding with a board-specific clock-output primitive
    // if required by the FPGA. Preserve this same-phase timing relationship.
    assign SD_clk = clk;

    integer i;
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            read_ptr <= 0;
            write_ptr <= 0;
            queue_count <= 0;
            request_armed <= 1'b1;
            for (i = 0; i < REQUEST_DEPTH; i = i + 1) begin
                queue_address[i] <= 0;
                queue_wdata[i] <= 0;
                queue_write[i] <= 0;
            end
        end else begin
            if (!BRIDGE_req) request_armed <= 1'b1;
            else if (enqueue) request_armed <= 1'b0;
            if (enqueue) begin
                queue_address[write_ptr] <= BRIDGE_address;
                queue_wdata[write_ptr] <= BRIDGE_wdata;
                queue_write[write_ptr] <= !BRIDGE_rw;
                write_ptr <= (write_ptr == LAST_SLOT[PTR_WIDTH-1:0]) ?
                              {PTR_WIDTH{1'b0}} : write_ptr + 1'b1;
            end
            if (dequeue)
                read_ptr <= (read_ptr == LAST_SLOT[PTR_WIDTH-1:0]) ?
                             {PTR_WIDTH{1'b0}} : read_ptr + 1'b1;
            case ({enqueue, dequeue})
                2'b10: queue_count <= queue_count + 1'b1;
                2'b01: queue_count <= queue_count - 1'b1;
                default: begin end
            endcase
        end
    end

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            state <= ST_POWERUP;
            sd_cmd <= CMD_INHIBIT;
            SD_addr <= 0;
            SD_ba <= 0;
            SD_dqm <= 4'b1111;
            SD_cke <= 0;
            SD_ready <= 0;
            BRIDGE_rdata <= 0;
            BRIDGE_rdata_valid <= 0;
            BRIDGE_read_captured <= 0;
            BRIDGE_done <= 0;
            BRIDGE_refresh_done <= 0;
            power_count <= N_POWERUP[POWER_WIDTH-1:0];
            wait_count <= 0;
            row_count <= 0;
            refresh_count <= 0;
            refresh_tracking <= 0;
            refresh_pending <= 0;
            refresh_request_armed <= 1;
            init_refresh_remaining <= 0;
            sd_data_out <= 0;
            active_wdata <= 0;
            active_column <= 0;
            active_wstrb <= 0;
            active_write <= 0;
            oe_write <= 0;
            write_hold <= 0;
        end else begin
            sd_cmd <= CMD_NOP;
            SD_cke <= 1'b1;
            SD_dqm <= 4'b1111;
            oe_write <= 1'b0;
            BRIDGE_rdata_valid <= 1'b0;
            BRIDGE_read_captured <= 1'b0;
            BRIDGE_done <= 1'b0;
            BRIDGE_refresh_done <= 1'b0;
            if (!BRIDGE_refresh_req) refresh_request_armed <= 1'b1;
            else if (accept_refresh) refresh_request_armed <= 1'b0;
            if (accept_refresh) refresh_pending <= 1'b1;
            if (row_count != 0) row_count <= row_count - 1'b1;
            if (refresh_tracking) begin
                if (refresh_count < REFRESH_LIMIT[REFRESH_WIDTH-1:0])
                    refresh_count <= refresh_count + 1'b1;
            end else refresh_count <= 0;

            case (state)
                ST_POWERUP: begin
                    if (power_count != 0) power_count <= power_count - 1'b1;
                    else begin
                        sd_cmd <= CMD_PRECHARGE;
                        SD_addr <= 13'h0400; // A10=1: precharge all banks
                        SD_ba <= 0;
                        wait_count <= WAIT_RP_INIT[WAIT_WIDTH-1:0];
                        state <= ST_INIT_RP;
                    end
                end
                ST_INIT_RP: begin
                    if (wait_count != 0) wait_count <= wait_count - 1'b1;
                    else begin
                        sd_cmd <= CMD_REFRESH;
                        refresh_count <= 0;
                        refresh_tracking <= 1'b1;
                        init_refresh_remaining <= INIT_REMAINING[INIT_REF_WIDTH-1:0];
                        wait_count <= WAIT_RFC_INIT[WAIT_WIDTH-1:0];
                        state <= ST_INIT_REFRESH;
                    end
                end
                ST_INIT_REFRESH: begin
                    if (wait_count != 0) wait_count <= wait_count - 1'b1;
                    else if (init_refresh_remaining != 0) begin
                        sd_cmd <= CMD_REFRESH;
                        refresh_count <= 0;
                        init_refresh_remaining <= init_refresh_remaining - 1'b1;
                        wait_count <= WAIT_RFC_INIT[WAIT_WIDTH-1:0];
                    end else begin
                        sd_cmd <= CMD_MODE;
                        SD_addr <= MODE;
                        SD_ba <= 0;
                        wait_count <= WAIT_MRD_INIT[WAIT_WIDTH-1:0];
                        state <= ST_INIT_MODE;
                    end
                end
                ST_INIT_MODE: begin
                    if (wait_count != 0) wait_count <= wait_count - 1'b1;
                    else begin
                        SD_ready <= 1'b1;
                        state <= ST_IDLE;
                    end
                end
                ST_IDLE: begin
                    if (refresh_due || refresh_requested) begin
                        sd_cmd <= CMD_REFRESH;
                        refresh_count <= 0;
                        wait_count <= N_RFC[WAIT_WIDTH-1:0];
                        state <= ST_REFRESH_WAIT;
                    end else if (dequeue) begin
                        sd_cmd <= CMD_ACTIVE;
                        SD_addr <= {2'b00, queue_address[read_ptr][21:11]};
                        SD_ba <= queue_address[read_ptr][23:22];
                        active_column <= queue_address[read_ptr][10:2];
                        active_wdata <= queue_wdata[read_ptr];
                        active_wstrb <= 4'b0001 << queue_address[read_ptr][1:0];
                        active_write <= queue_write[read_ptr];
                        row_count <= N_ROW[ROW_WIDTH-1:0];
                        wait_count <= WAIT_RCD_INIT[WAIT_WIDTH-1:0];
                        state <= ST_RCD;
                    end
                end
                ST_RCD: begin
                    if (wait_count != 0) wait_count <= wait_count - 1'b1;
                    else if (active_write) begin
                        sd_cmd <= CMD_WRITE;
                        SD_addr <= {4'b0000, active_column}; // explicit PRE later
                        SD_dqm <= ~active_wstrb;
                        sd_data_out <= {4{active_wdata}};
                        oe_write <= 1'b1;
                        write_hold <= 1'b1;
                        wait_count <= N_WR[WAIT_WIDTH-1:0];
                        state <= ST_WRITE_WAIT;
                    end else begin
                        sd_cmd <= CMD_READ;
                        SD_addr <= {4'b0000, active_column};
                        SD_dqm <= 4'b0000;
                        wait_count <= WAIT_READ_INIT[WAIT_WIDTH-1:0];
                        state <= ST_READ_WAIT;
                    end
                end
                ST_READ_WAIT: begin
                    SD_dqm <= 4'b0000;
                    if (wait_count != 0) wait_count <= wait_count - 1'b1;
                    else begin
                        BRIDGE_rdata <= SD_data;
                        BRIDGE_read_captured <= 1'b1;
                        state <= ST_READ_CLOSE;
                    end
                end
                ST_READ_CLOSE: begin
                    if (row_count == 0) begin
                        sd_cmd <= CMD_PRECHARGE;
                        SD_addr <= 13'h0400;
                        wait_count <= N_RP[WAIT_WIDTH-1:0];
                        state <= ST_PRECHARGE_WAIT;
                    end
                end
                ST_WRITE_WAIT: begin
                    SD_dqm <= ~active_wstrb;
                    // Keep driving through one extra edge AFTER WRITE is
                    // sampled, giving at least a period of data hold at pins.
                    if (write_hold) begin
                        oe_write <= 1'b1;
                        write_hold <= 1'b0;
                    end
                    if (wait_count != 0) wait_count <= wait_count - 1'b1;
                    else if (row_count == 0) begin
                        sd_cmd <= CMD_PRECHARGE;
                        SD_addr <= 13'h0400;
                        wait_count <= N_RP[WAIT_WIDTH-1:0];
                        state <= ST_PRECHARGE_WAIT;
                    end
                end
                ST_PRECHARGE_WAIT: begin
                    if (wait_count != 0) wait_count <= wait_count - 1'b1;
                    else begin
                        BRIDGE_done <= 1'b1;
                        BRIDGE_rdata_valid <= !active_write;
                        state <= ST_IDLE;
                    end
                end
                ST_REFRESH_WAIT: begin
                    if (wait_count != 0) wait_count <= wait_count - 1'b1;
                    else begin
                        BRIDGE_refresh_done <= refresh_pending;
                        refresh_pending <= 1'b0;
                        state <= ST_IDLE;
                    end
                end
                default: begin
                    // Recover unknown state through initialization, rather
                    // than issuing ACTIVE with potentially open SDRAM banks.
                    state <= ST_POWERUP;
                    sd_cmd <= CMD_INHIBIT;
                    SD_ready <= 0;
                    power_count <= N_POWERUP[POWER_WIDTH-1:0];
                    refresh_tracking <= 0;
                end
            endcase
        end
    end

    // synthesis translate_off
    initial begin
        if ((SPEED_GRADE != 5 && SPEED_GRADE != 6 && SPEED_GRADE != 75) ||
            CLOCK_HZ < 1_000_000 ||
            CLOCK_HZ > ((SPEED_GRADE == 5) ? 200_000_000 :
                        ((SPEED_GRADE == 6) ? 166_666_666 : 133_333_333)) ||
            (CAS_LATENCY == 2 && CLOCK_HZ >
                ((SPEED_GRADE == 75) ? 100_000_000 : 133_333_333)) ||
            POWERUP_DELAY_US < 200 || TIMING_GUARD_CYCLES < 0 ||
            INIT_REFRESH_COUNT < 2 || T_RCD_NS < 1 || T_RP_NS < 1 ||
            T_RAS_NS < 1 || T_RC_NS < 1 || T_RFC_NS < 1 || T_WR_NS < 0 ||
            T_WR_CYCLES < 1 || T_MRD_CYCLES < 2 ||
            (CAS_LATENCY != 2 && CAS_LATENCY != 3) || REQUEST_DEPTH < 1 ||
            REFRESH_INTERVAL < N_RFC + T_MRD_CYCLES + 4) begin
            $display("ERROR: invalid W9825G6KH timing/frequency/speed-grade/queue parameters");
            $stop;
        end
    end
    // synthesis translate_on
endmodule
