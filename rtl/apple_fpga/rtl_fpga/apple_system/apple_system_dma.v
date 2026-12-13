// Dual-mode DMA command engine. All state is synchronous to clk.
// Standalone Phase 6A: SPI and bus-owner mux integration follow separately.
module apple_system_dma (
    input  wire        clk,
    input  wire        reset_n,

    // Semantic register interface from the transport. The SPI slave owns
    // selector decoding, stages these bytes and emits one-cycle strobes.
    // No SPI selector numbers, frame timing or serial protocol here.
    input  wire [7:0]  dma_addr_l,
    input  wire [7:0]  dma_addr_h,
    input  wire [7:0]  dma_addr_bank,
    input  wire [7:0]  data_in,
    input  wire [7:0]  control,
    input  wire        addr_l_wr,
    input  wire        addr_h_wr,
    input  wire        addr_bank_wr,
    input  wire        control_wr,
    input  wire        write_req,
    input  wire        read_req,
    input  wire        read_ack,
    output wire [7:0]  status,
    output reg  [7:0]  data_out,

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
            data_out      <= 8'd0;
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
                                data_out <= response_seen ? response_byte : dma_rdata;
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
            end else if (state != FAULT) begin
                // The transport supplies mutually exclusive strobes. Store
                // only accepted register writes, so an ignored SPI frame
                // cannot change an active request or the live address.
                if (control_wr) begin
                    // Bit 3 is W1C command error; bits 7:4 reserved.
                    if (busy || result_valid || control[7:4] != 4'd0)
                        command_error <= 1'b1;
                    else begin
                        halt_requested <= control[0];
                        target_memory <= control[1];
                        auto_inc <= control[2];
                        if (control[3]) command_error <= 1'b0;
                    end
                end else if (addr_l_wr || addr_h_wr || addr_bank_wr) begin
                    if (busy || result_valid)
                        command_error <= 1'b1;
                    else begin
                        if (addr_l_wr)    dma_addr[7:0]   <= dma_addr_l;
                        if (addr_h_wr)    dma_addr[15:8]  <= dma_addr_h;
                        if (addr_bank_wr) dma_addr[23:16] <= dma_addr_bank;
                    end
                end else if (write_req || read_req) begin
                    if (busy || result_valid || !halt_requested ||
                        !bus_granted || !cpu_halted || !address_valid ||
                        (write_req && !write_allowed))
                        command_error <= 1'b1;
                    else begin
                        dma_rw <= read_req;
                        dma_wdata <= read_req ? 8'd0 : data_in;
                        response_seen <= 1'b0;
                        state <= QUEUED;
                    end
                end else if (read_ack) begin
                    // Acknowledge only a result advertised and consumed by
                    // the transport. Aborted frames must not assert read_ack.
                    if (result_valid) result_valid <= 1'b0;
                end
            end
        end
    end
endmodule
