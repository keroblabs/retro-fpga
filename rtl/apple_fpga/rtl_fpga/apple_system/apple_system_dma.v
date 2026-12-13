// Dual-mode DMA engine. All state is synchronous to clk.
// The transport stages address/data and commits a command with control_wr.
// No SPI selectors, framing or clocks are known to this module.
module apple_system_dma (
    input  wire        clk,
    input  wire        reset_n,

    // Staged registers and single command strobe from the transport.
    input  wire [7:0]  dma_addr_l,
    input  wire [7:0]  dma_addr_h,
    input  wire [7:0]  dma_addr_bank,
    input  wire [7:0]  data_in,
    input  wire [7:0]  control,
    input  wire        control_wr,
    output reg  [7:0]  data_out,
    output wire [7:0]  status,

    // The CPU wrapper acknowledges a safe stop before DMA takes ownership.
    output wire        halt_request,
    input  wire        cpu_halted,
    output reg         bus_granted,

    // Free-running bus schedule and genuine memory readiness.
    input  wire        cpu_ready,
    input  wire        cpu_rise_ce,
    input  wire        cpu_fall_ce,
    input  wire        boot_active,

    // Common transaction bundle for either injection point.
    output wire        dma_cpu_sel,
    output wire        dma_memory_sel,
    output wire        dma_cycle,
    output wire        dma_rise_ce,
    output wire        dma_fall_ce,
    output reg  [23:0] dma_addr,
    output reg         dma_rw,
    output wire        dma_m1,
    output reg  [7:0]  dma_wdata,

    // Response from the selected bus path only.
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
    reg halt_requested, target_memory;
    reg read_complete, write_complete, command_error;
    reg sequence_valid;
    reg response_seen;
    reg [7:0] response_byte;

    // Control bits are sampled ONLY on control_wr. READ and WRITE are
    // commands, not levels or edges of persistent transport registers.
    wire request_halt   = control[0];
    wire request_memory = control[1];
    wire request_inc    = control[2];
    wire clear_error    = control[3];
    wire request_read   = control[4];
    wire request_write  = control[5];
    wire request_access = request_read || request_write;

    wire busy = state != IDLE;
    wire complete = dma_done && (!dma_rw || dma_rdata_valid);

    // dma_addr retains the last accepted transaction address. It becomes
    // a valid continuation address only when that transaction completes.
    // Validate the candidate BEFORE latching it; never truncate or wrap
    // an out-of-range increment into an accessible address.
    wire [24:0] candidate_addr = request_inc ?
        ({1'b0, dma_addr} + 25'd1) :
        {1'b0, dma_addr_bank, dma_addr_h, dma_addr_l};

    wire candidate_valid = request_memory ?
        (candidate_addr < 25'h110000) :
        (candidate_addr < 25'h010000);

    wire candidate_write_allowed = !request_memory || boot_active ||
                                   (candidate_addr < 25'h100000);
    wire active_write_allowed = !target_memory || boot_active ||
                                (dma_addr < 24'h100000);

    // Acquire/release only at a physical falling boundary. Retain the
    // halt request until the grant has actually been released.
    assign halt_request = halt_requested || bus_granted;
    assign dma_cpu_sel = bus_granted && !target_memory;
    assign dma_memory_sel = bus_granted && target_memory;

    // Arm on a physical fall, ahead of the next bridge capture. Keep the
    // selected transaction stable through the high phase. The system mux
    // must deselect SDRAM when DMA owns the bus but dma_cycle is low.
    assign dma_cycle = bus_granted && cpu_halted &&
                       ((state == ARMED && cpu_ready) || state == ACTIVE);
    assign dma_rise_ce = dma_cycle && (state == ARMED) && cpu_rise_ce;
    assign dma_fall_ce = dma_cycle && (state == ACTIVE) && cpu_fall_ce;
    assign dma_m1 = 1'b0;

    // [7] fatal, [6] write complete, [5] halt requested, [4] memory mode,
    // [3] sticky command error, [2] read complete, [1] busy, [0] grant.
    // Data and status are non-destructive reads at the transport.
    assign status = {state == FAULT, write_complete, halt_requested,
                     target_memory, command_error, read_complete,
                     busy, bus_granted};

    always @(posedge clk) begin
        if (!reset_n) begin
            state          <= IDLE;
            halt_requested <= 1'b0;
            bus_granted    <= 1'b0;
            target_memory  <= 1'b0;
            dma_addr       <= 24'd0;
            dma_rw         <= 1'b1;
            dma_wdata      <= 8'd0;
            data_out       <= 8'd0;
            read_complete  <= 1'b0;
            write_complete <= 1'b0;
            command_error  <= 1'b0;
            sequence_valid <= 1'b0;
            response_seen  <= 1'b0;
            response_byte  <= 8'd0;
        end else begin
            if (cpu_fall_ce && state == IDLE) begin
                if (halt_requested && cpu_halted)
                    bus_granted <= 1'b1;
                else if (!halt_requested)
                    bus_granted <= 1'b0;
            end

            case (state)
                QUEUED: begin
                    if (cpu_fall_ce && cpu_ready && cpu_halted) begin
                        // Recheck ROM protection before driving the bus.
                        if (!dma_rw && !active_write_allowed) begin
                            command_error <= 1'b1;
                            state <= IDLE;
                        end else begin
                            state <= ARMED;
                        end
                    end
                end

                ARMED: begin
                    if (dma_rise_ce) begin
                        // Only responses after the selected rise belong
                        // to this request; ignore preceding idle slots.
                        response_seen <= 1'b0;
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
                                read_complete <= 1'b1;
                            end else begin
                                write_complete <= 1'b1;
                            end
                            sequence_valid <= 1'b1;
                            state <= IDLE;
                        end else begin
                            // A write may have committed without an ack.
                            // Do not retry or resume automatically.
                            command_error <= 1'b1;
                            state <= FAULT;
                        end
                    end
                end

                default: begin end
            endcase

            // CPU acknowledgement must remain asserted while granted.
            // A fatal ownership/timing violation requires system reset.
            if (bus_granted && !cpu_halted) begin
                halt_requested <= 1'b1;
                command_error <= 1'b1;
                sequence_valid <= 1'b0;
                state <= FAULT;
            end else if (control_wr && state != FAULT) begin
                if (busy || (control[7:6] != 2'b00) ||
                    (request_read && request_write)) begin
                    command_error <= 1'b1;
                end else if (request_access) begin
                    // Establish ownership and target with a control-only
                    // command first. A transfer must use the granted mode.
                    if (!request_halt || !halt_requested ||
                        !bus_granted || !cpu_halted ||
                        (request_memory != target_memory) ||
                        (request_inc && !sequence_valid) ||
                        !candidate_valid ||
                        (request_write && !candidate_write_allowed)) begin
                        command_error <= 1'b1;
                    end else begin
                        // Atomic snapshot of the staged transaction.
                        dma_addr <= candidate_addr[23:0];
                        dma_rw <= request_read;
                        dma_wdata <= request_write ? data_in : 8'd0;
                        read_complete <= 1'b0;
                        write_complete <= 1'b0;
                        sequence_valid <= 1'b0;
                        response_seen <= 1'b0;
                        if (clear_error)
                            command_error <= 1'b0;
                        state <= QUEUED;
                    end
                end else begin
                    // Control-only write: configure ownership and target.
                    // INC has meaning only for a READ or WRITE command.
                    halt_requested <= request_halt;
                    target_memory <= request_memory;
                    if (!request_halt || (request_memory != target_memory))
                        sequence_valid <= 1'b0;
                    if (clear_error)
                        command_error <= 1'b0;
                end
            end
        end
    end
endmodule
