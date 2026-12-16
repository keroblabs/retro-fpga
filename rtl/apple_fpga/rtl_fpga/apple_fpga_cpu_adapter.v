// P65C816 -> fixed-phase Apple system CPU bus. All storage and IO
// are owned by apple_fpga_core; this adapter contains no memory model.
// Bank zero is the Apple IIe CPU address space; extended AUX is selected
// by the existing C073 switch, not by silently truncating native addresses.
module apple_fpga_cpu_adapter (
    input wire clk, reset_n,
    input wire cpu_ready, cpu_rise_ce, cpu_fall_ce,
    input wire irq_n, nmi_n, abort_n,
    output wire [23:0] cpu_address24,
    output wire [15:0] core_addr,
    output wire core_rw, core_m1, core_valid,
    output wire [7:0] core_wdata,
    input wire [7:0] core_rdata,
    input wire core_rdata_valid, core_done, core_halt_request,
    output reg core_halted,
    output wire core_vpa, core_vda, core_mlb, core_vpb,
    output wire cpu_ce, cpu_retire,
    output reg cpu_bus_error
);
    wire cpu_reset_n = reset_n && cpu_ready;
    wire raw_valid = core_vpa || core_vda;
    wire bank_zero = cpu_address24[23:16] == 8'd0;
    assign core_addr = cpu_address24[15:0];
    assign core_m1 = core_vpa && core_vda;
    assign core_valid = cpu_reset_n && !core_halted && !cpu_bus_error &&
                        raw_valid && bank_zero;

    reg phase_started, cycle_valid, cycle_read, response_seen;
    wire response_now = core_done && (!cycle_read || core_rdata_valid);
    // Internal cycles advance on the same physical falling edge, but do
    // not need a system response. A valid request must have exactly one
    // completed bus response before this edge.
    wire retire_ready = !cycle_valid || response_seen || response_now;
    assign cpu_ce = cpu_reset_n && cpu_fall_ce && phase_started &&
                    !core_halted && !cpu_bus_error;

    // The existing CPU's RDY_OUT is its actual execution enable (EN).
    // Do not use it as an independent combinational bus-ready input.
    P65C816 u_cpu (
        .CLK(clk), .RST_N(cpu_reset_n), .CE(cpu_ce),
        .RDY_IN(retire_ready), .NMI_N(nmi_n), .IRQ_N(irq_n),
        .ABORT_N(abort_n), .D_IN(core_rdata), .D_OUT(core_wdata),
        .A_OUT(cpu_address24), .WE_N(core_rw), .RDY_OUT(cpu_retire),
        .VPA(core_vpa), .VDA(core_vda), .MLB(core_mlb), .VPB(core_vpb)
    );

    always @(posedge clk) begin
        if (!cpu_reset_n) begin
            phase_started <= 1'b0;
            cycle_valid <= 1'b0;
            cycle_read <= 1'b0;
            response_seen <= 1'b0;
            core_halted <= 1'b0;
            cpu_bus_error <= 1'b0;
        end else begin
            if (cpu_rise_ce) begin
                // Ignore the partial phase on which cpu_ready is raised.
                phase_started <= !core_halted && !cpu_bus_error;
                cycle_valid <= core_valid;
                cycle_read <= core_rw;
                response_seen <= 1'b0;
                if (!core_halted && !cpu_bus_error && raw_valid && !bank_zero)
                    cpu_bus_error <= 1'b1;
            end else if (phase_started && cycle_valid && response_now)
                response_seen <= 1'b1;

            if (cpu_fall_ce) begin
                phase_started <= 1'b0;
                if (core_halted) begin
                    // The DMA engine holds the request through grant
                    // release. Acknowledgement drops on a later fall.
                    if (!core_halt_request)
                        core_halted <= 1'b0;
                end else if (phase_started && !cpu_bus_error) begin
                    // Fail closed: a missed deadline may follow a
                    // committed write; never repeat it automatically.
                    // WAI/STP are not yet supported by this integration
                    // gate: a non-advancing core also requires reset.
                    if (!retire_ready || !cpu_retire)
                        cpu_bus_error <= 1'b1;
                    else if (core_halt_request && core_mlb)
                        core_halted <= 1'b1;
                end
            end
        end
    end
endmodule
