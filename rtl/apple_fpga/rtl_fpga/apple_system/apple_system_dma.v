// Dual-mode DMA command engine. All state is synchronous to clk.
// Standalone Phase 6A: SPI and bus-owner mux integration follow separately.
module apple_system_dma (
    input  wire        clk,
    input  wire        reset_n,

    // Completed SPI frames, already synchronized to clk.
    input  wire        cmd_valid,
    input  wire [4:0]  cmd_sel,
    input  wire [7:0]  cmd_data,
    output wire [7:0]  status,
    output reg  [7:0]  read_data,

    // Actual CPU stop acknowledgement; never inferred from halt_request.
    output wire        halt_request,
    input  wire        cpu_halted,
    output reg         bus_granted,

    // Free-running physical bus schedule and memory readiness.
    input  wire        cpu_ready,
    input  wire        cpu_rise_ce,
    input  wire        cpu_fall_ce,
    input  wire        boot_active,

    // Common request bundle for either injection point.
    output wire        dma_cpu_sel,
    output wire        dma_memory_sel,
    output wire        dma_cycle,
    output wire        dma_rise_ce,
    output wire        dma_fall_ce,
    output reg  [23:0] dma_addr,
    output reg         dma_rw,
    output wire        dma_m1,
    output reg  [7:0]  dma_wdata,

    // Completion from the SELECTED path only. In CPU mode this includes
    // local IO/PROM; in memory mode it is the actual bridge response.
    input  wire        dma_done,
    input  wire        dma_rdata_valid,
    input  wire [7:0]  dma_rdata
);
    localparam [4:0] CMD_CONTROL = 5'd9,
                     CMD_ADDR_LO = 5'd10,
                     CMD_ADDR_HI = 5'd11,
                     CMD_ADDR_BANK = 5'd12,
                     CMD_WRITE = 5'd13,
                     CMD_READ = 5'd14,
                     CMD_READ_DATA = 5'd15;

    localparam [2:0] IDLE   = 3'd0,
                     QUEUED = 3'd1,
                     ARMED  = 3'd2,
                     ACTIVE = 3'd3,
                     FAULT  = 3'd4;

    reg [2:0] state;
    reg halt_requested, target_memory, auto_inc;
    reg result_valid, command_error;
    reg response_seen;
    reg [7:0] response_byte;

    wire busy = state != IDLE;
    wire complete = dma_done && (!dma_rw || dma_rdata_valid);
    wire address_valid = target_memory ? (dma_addr < 24'h110000) :
                                         (dma_addr[23:16] == 8'd0);
    wire write_allowed = !target_memory || boot_active ||
                         (dma_addr < 24'h100000);

    // Never release the CPU before the bus grant itself is retired.
    assign halt_request = halt_requested || bus_granted;
    assign dma_cpu_sel = bus_granted && !target_memory;
    assign dma_memory_sel = bus_granted && target_memory;

    // Arm only at a physical fall, before the next bridge capture. Keep
    // request pins stable through the complete high phase. An idle owned
    // slot MUST be deselected at the downstream SDRAM mux.
    assign dma_cycle = bus_granted && cpu_halted &&
                       ((state == ARMED && cpu_ready) || state == ACTIVE);
    assign dma_rise_ce = dma_cycle && (state == ARMED) && cpu_rise_ce;
    assign dma_fall_ce = dma_cycle && (state == ACTIVE) && cpu_fall_ce;
    assign dma_m1 = 1'b0;

    // [7] fatal (reset required), [6] increment, [5] halt requested,
    // [4] direct memory target, [3] command error, [2] read result ready,
    // [1] busy (also in fatal state), [0] bus grant.
    assign status = {state == FAULT, auto_inc, halt_requested,
                     target_memory, command_error, result_valid,
                     busy, bus_granted};

    always @(posedge clk) begin
        if (!reset_n) begin
            state          <= IDLE;
            halt_requested <= 1'b0;
            bus_granted    <= 1'b0;
            target_memory  <= 1'b0;
            auto_inc       <= 1'b0;
            dma_addr       <= 24'd0;
            dma_rw         <= 1'b1;
            dma_wdata      <= 8'd0;
            result_valid   <= 1'b0;
            read_data      <= 8'd0;
            command_error  <= 1'b0;
            response_seen  <= 1'b0;
            response_byte  <= 8'd0;
        end else begin
            // CPU wrapper holds cpu_halted until halt_request is released.
            // Change ownership only at the physical falling boundary.
            if (cpu_fall_ce && state == IDLE) begin
                if (halt_requested && cpu_halted)
                    bus_granted <= 1'b1;
                else if (!halt_requested)
                    bus_granted <= 1'b0;
            end

            case (state)
                QUEUED: begin
                    if (cpu_fall_ce && cpu_ready && cpu_halted) begin
                        if (!dma_rw && !write_allowed) begin
                            command_error <= 1'b1;
                            state <= IDLE;
                        end else
                            state <= ARMED;
                    end
                end
                ARMED: begin
                    if (dma_rise_ce) begin
                        response_seen <= complete;
                        if (complete && dma_rw)
                            response_byte <= dma_rdata;
                        state <= ACTIVE;
                    end
                end
                ACTIVE: begin
                    if (complete && !response_seen) begin
                        response_seen <= 1'b1;
                        if (dma_rw)
                            response_byte <= dma_rdata;
                    end
                    if (cpu_fall_ce) begin
                        if (response_seen || complete) begin
                            if (dma_rw) begin
                                read_data <= response_seen ? response_byte : dma_rdata;
                                result_valid <= 1'b1;
                            end
                            if (auto_inc)
                                dma_addr <= dma_addr + 24'd1;
                            state <= IDLE;
                        end else begin
                            // The fixed bridge schedule has been violated.
                            // Do not repeat a write or release the CPU.
                            command_error <= 1'b1;
                            state <= FAULT;
                        end
                    end
                end
                default: begin end
            endcase

            // Loss of a granted halt is a fatal ownership violation.
            // Fault keeps halt_request asserted until external reset.
            if (bus_granted && !cpu_halted) begin
                halt_requested <= 1'b1;
                command_error <= 1'b1;
                state <= FAULT;
            end else if (cmd_valid && state != FAULT) begin
                case (cmd_sel)
                    CMD_CONTROL: begin
                        // Bit 3 is W1C command error; bits 7:4 reserved.
                        // No target/control mutation with pending result.
                        if (busy || result_valid || cmd_data[7:4] != 4'd0)
                            command_error <= 1'b1;
                        else begin
                            halt_requested <= cmd_data[0];
                            target_memory <= cmd_data[1];
                            auto_inc <= cmd_data[2];
                            if (cmd_data[3]) command_error <= 1'b0;
                        end
                    end
                    CMD_ADDR_LO, CMD_ADDR_HI, CMD_ADDR_BANK: begin
                        if (busy || result_valid)
                            command_error <= 1'b1;
                        else begin
                            case (cmd_sel)
                                CMD_ADDR_LO:   dma_addr[7:0]   <= cmd_data;
                                CMD_ADDR_HI:   dma_addr[15:8]  <= cmd_data;
                                CMD_ADDR_BANK: dma_addr[23:16] <= cmd_data;
                                default: begin end
                            endcase
                        end
                    end
                    CMD_WRITE, CMD_READ: begin
                        if (busy || result_valid || !halt_requested ||
                            !bus_granted || !cpu_halted || !address_valid ||
                            (cmd_sel == CMD_WRITE && !write_allowed))
                            command_error <= 1'b1;
                        else begin
                            dma_rw <= cmd_sel == CMD_READ;
                            dma_wdata <= cmd_data;
                            response_seen <= 1'b0;
                            state <= QUEUED;
                        end
                    end
                    // SPI must forward this command only if a ready result
                    // was advertised at selector decode and the frame commits.
                    CMD_READ_DATA: begin
                        if (result_valid) result_valid <= 1'b0;
                    end
                    default: begin end // status poll, unassigned selectors
                endcase
            end
        end
    end
endmodule
