// FPGA-only Apple system control plane, derived from rtl_single/cpld_top.v.
// No CPU core or SDRAM controller is instantiated here.
module apple_system #(
    parameter integer CLOCK_HZ = 100_700_000,
    parameter BOOT_ROM_FILE = "boot_rom.hex"
) (
    input wire clk,
    // SPI reset asserts asynchronously; CPU state resets on master edges.
    /* verilator lint_off SYNCASYNCNET */
    input wire reset_n,
    /* verilator lint_on SYNCASYNCNET */
    // From apple_vga_memory; all enables are synchronous to clk.
    input wire cpu_ready, cpu_rise_ce, cpu_fall_ce,
    output wire core_reset_n, core_irq_n,
    input wire [9:0] debug_cpu_state, // bus error, VPB, address bank
    // CPU core side: stable from before rise through fall.
    input wire [15:0] core_addr,
    input wire core_rw, core_m1,
    input wire core_valid, // VPA || VDA; low suppresses all CPU bus side effects
    input wire [7:0] core_wdata,
    output wire [7:0] core_rdata,
    output wire core_rdata_valid, core_done,
    // CPU wrapper: acknowledge only after the last bus cycle retires.
    output wire core_halt_request,
    input wire core_halted,
    // Direct connection to apple_vga_memory's CPU port.
    output wire [23:0] cpu_addr,
    output wire cpu_sdram_n, cpu_rw, cpu_m1,
    output wire [7:0] cpu_wdata,
    input wire [7:0] cpu_rdata,
    input wire cpu_rdata_valid, cpu_done,
    // Direct connection to apple_vga_memory's video controls.
    output wire SW_TEXT, SW_MIXED, SW_PAGE2, SW_HIRES, SW_ALTCHAR, SW_80COL,
    output wire dhires_enable, color_enable,
    input wire v_blanking,
    input wire spi_cs, spi_clk, spi_mosi,
    output wire spi_miso,
    input wire sd_card_detect_n, sd_spi_miso,
    output wire sd_spi_mosi, sd_spi_sclk, sd_spi_cs_n,
    input wire CAS_IN,
    output wire CAS_OUT, SPK_OUT, AN0, AN1, AN2, AN3
);
    // Physical timebase continues during halt. Ignore the initial
    // partial phase when the memory subsystem becomes ready.
    wire physical_rise = cpu_ready && cpu_rise_ce;
    reg physical_started;
    wire physical_fall = cpu_ready && cpu_fall_ce && physical_started;

    always @(posedge clk) begin
        if (!reset_n)
            physical_started <= 1'b0;
        else if (physical_rise)
            physical_started <= 1'b1;
        else if (cpu_fall_ce)
            physical_started <= 1'b0;
    end

    // Transport staging and DMA execution are independent modules.
    wire [7:0] dma_addr_l, dma_addr_h, dma_addr_bank;
    wire [7:0] dma_data_in, dma_control, dma_data_out, dma_status;
    wire dma_control_wr;
    wire dma_granted, dma_cpu_sel, dma_memory_sel;
    wire dma_cycle, dma_rise_ce, dma_fall_ce;
    wire [23:0] dma_addr;
    wire dma_rw, dma_m1;
    wire [7:0] dma_wdata;

    // Mux 1: CPU-side bus master. A stopped CPU must not issue a cycle
    // even in the interval before DMA grant.
    wire core_selected = core_reset_n && !dma_granted && !core_halted;
    wire core_bus_selected = core_selected && core_valid;
    wire sys_selected = core_reset_n && (core_bus_selected || (dma_cpu_sel && dma_cycle));
    wire [15:0] sys_addr = dma_cpu_sel ? dma_addr[15:0] : core_addr;
    wire sys_rw = dma_cpu_sel ? dma_rw : core_rw;
    wire sys_m1 = dma_cpu_sel ? dma_m1 : core_m1;
    wire [7:0] sys_wdata = dma_cpu_sel ? dma_wdata : core_wdata;
    wire rise = core_reset_n && (dma_cpu_sel ? dma_rise_ce :
                (core_bus_selected && physical_rise));

    reg cycle_started;
    wire fall = cycle_started && (dma_cpu_sel ? dma_fall_ce :
                                   (core_selected && physical_fall));

    always @(posedge clk) begin
        if (!core_reset_n)
            cycle_started <= 1'b0;
        else if (rise)
            cycle_started <= 1'b1;
        else if (cpu_fall_ce)
            cycle_started <= 1'b0;
    end

    // CPU and CPU-mapped DMA share the existing system response path.
    reg [7:0] sys_rdata;
    reg sys_rdata_valid, sys_done;

    assign core_rdata       = core_bus_selected ? sys_rdata : 8'd0;
    assign core_rdata_valid = core_bus_selected && sys_rdata_valid;
    assign core_done        = core_bus_selected && sys_done;

    reg boot_active;
    wire cpu_reset_request, spi_irq_n;
    assign core_irq_n = !core_reset_n || boot_active || spi_irq_n;
    reg cpu_reset_pending;
    reg [4:0] reset_cycles;
    assign core_reset_n = reset_n && (reset_cycles == 0);

    // Finish the current physical high phase before asserting reset.
    // Release on a falling phase after 16 full CPU periods. Do not
    // re-enable the bootstrap overlay, reset SDRAM, PLL or SPI.
    always @(posedge clk) begin
        if (!reset_n) begin
            cpu_reset_pending <= 1'b0;
            reset_cycles <= 5'd0;
        end else if (boot_active) begin
            cpu_reset_pending <= 1'b0;
        end else begin
            if (cpu_reset_request) cpu_reset_pending <= 1'b1;
            if (physical_fall) begin
                if (reset_cycles != 0)
                    reset_cycles <= reset_cycles - 1'b1;
                else if (cpu_reset_pending || cpu_reset_request) begin
                    reset_cycles <= 5'd16;
                    cpu_reset_pending <= 1'b0;
                end
            end
        end
    end

    apple_system_dma u_dma (
        .clk             (clk),
        .reset_n         (core_reset_n),
        .dma_addr_l      (dma_addr_l),
        .dma_addr_h      (dma_addr_h),
        .dma_addr_bank   (dma_addr_bank),
        .data_in         (dma_data_in),
        .control         (dma_control),
        .control_wr      (dma_control_wr),
        .data_out        (dma_data_out),
        .status          (dma_status),
        .halt_request    (core_halt_request),
        .cpu_halted      (core_halted),
        .bus_granted     (dma_granted),
        .cpu_ready       (cpu_ready),
        .cpu_rise_ce     (cpu_rise_ce),
        .cpu_fall_ce     (cpu_fall_ce),
        .boot_active     (boot_active),
        .dma_cpu_sel     (dma_cpu_sel),
        .dma_memory_sel  (dma_memory_sel),
        .dma_cycle       (dma_cycle),
        .dma_rise_ce     (dma_rise_ce),
        .dma_fall_ce     (dma_fall_ce),
        .dma_addr        (dma_addr),
        .dma_rw          (dma_rw),
        .dma_m1          (dma_m1),
        .dma_wdata       (dma_wdata),
        .dma_done        (dma_memory_sel ? cpu_done : sys_done),
        .dma_rdata_valid (dma_memory_sel ? cpu_rdata_valid : sys_rdata_valid),
        .dma_rdata       (dma_memory_sel ? cpu_rdata : sys_rdata)
    );

    localparam [15:0] BOOT_ROM_BASE = 16'hfee0;
    localparam integer BOOT_ROM_DEPTH = 65536 - {16'b0, BOOT_ROM_BASE};
    localparam integer BOOT_ROM_ADDR_WIDTH = $clog2(BOOT_ROM_DEPTH);
    wire boot_rom_select=boot_active & sys_rw & (sys_addr >= BOOT_ROM_BASE);
    wire boot_exit_select=boot_active & ~sys_rw & (sys_addr==16'hc046);
    // The selected range fits in the low 9 bits of the base-relative offset.
    wire [BOOT_ROM_ADDR_WIDTH-1:0] boot_rom_offset =
        sys_addr[BOOT_ROM_ADDR_WIDTH-1:0] - BOOT_ROM_BASE[BOOT_ROM_ADDR_WIDTH-1:0];
    wire [7:0] boot_instruction;
    // Synchronous FPGA ROM: capture address at rise, consume q one
    // master edge later. The CPU has the rest of its high phase to sample.
    prom #(.DATA_WIDTH(8),.DEPTH(BOOT_ROM_DEPTH),.INIT_FILE(BOOT_ROM_FILE)) u_boot (
        .clock(clk),.rdaddress(boot_rom_offset),
        .rden(rise & boot_rom_select),.q(boot_instruction)
    );
    always @(posedge clk) begin
        if (!reset_n) boot_active <= 1'b1;
        else if (fall && boot_exit_select) boot_active <= 1'b0;
    end

    wire [23:0] mmu_addr;
    wire mmu_sdram_n, C0XX_N;
    wire SW_RAMRD,SW_RAMWR,SW_SLOTXROM,SW_SLOT3ROM,SW_ALTZP,SW_80STORE,page2_raw;
    wire EXP16_BANK,EXP16_RAM,EXP16_WRITE;
    apple_system_mmu u_mmu (
        .clk(clk),.reset_n(core_reset_n),.cpu_fall_ce(fall),.address(sys_addr),
        .rw(sys_rw),.C073_BANK_DATA(sys_wdata[3:0]),.boot_active(boot_active),
        .EXP16_BANK(EXP16_BANK),.EXP16_RAM(EXP16_RAM),.EXP16_WRITE(EXP16_WRITE),
        .SW_RAMRD(SW_RAMRD),.SW_RAMWR(SW_RAMWR),.SW_80STORE(SW_80STORE),
        .SW_HIRES(SW_HIRES),.SW_PAGE2(page2_raw),.SW_ALTZP(SW_ALTZP),
        .SW_SLOTXROM(SW_SLOTXROM),.SW_SLOT3ROM(SW_SLOT3ROM),
        .cpu_addr(mmu_addr),.cpu_sdram_n(mmu_sdram_n),.C0XX_N(C0XX_N)
    );
    // Mux 2: direct-memory DMA bypasses Apple address translation,
    // but uses the existing logical-address/cache/SDRAM interface.
    // Idle DMA slots remain deselected for video and refresh.
    wire sys_sdram_n = mmu_sdram_n | boot_rom_select | boot_exit_select |
                       ~cpu_ready | ~sys_selected;

    assign cpu_addr    = dma_memory_sel ? dma_addr : mmu_addr;
    assign cpu_rw      = dma_memory_sel ? dma_rw : sys_rw;
    assign cpu_m1      = dma_memory_sel ? dma_m1 : sys_m1;
    assign cpu_wdata   = dma_memory_sel ? dma_wdata : sys_wdata;
    assign cpu_sdram_n = dma_memory_sel ? (!dma_cycle || !cpu_ready || !core_reset_n) :
                                          sys_sdram_n;

    // Raw PAGE2 remains visible to MMU/status, but 80STORE forces video page 1.
    assign SW_PAGE2 = page2_raw & ~SW_80STORE;
    // Match the established CPLD C video observer for graphics width.
    assign dhires_enable = SW_80COL & (~SW_HIRES | ~AN3);
    // AppleColor RGB / Video-7 mode 00 selects 560x192 monochrome DHIRES.
    // Standard HGR and non-00 DHIRES modes keep colour enabled; text forces mono in VGA.
    wire [1:0] rgb_mode;
    assign color_enable = ~dhires_enable | (rgb_mode != 2'b00);

    wire DHIRES_state_n,PDL_STROBE_n,KBDSEL_n,C01X_N,C010_N,C06X_N,IOMEM_N;
    wire D7_c01x,D7_c06x,PDL0,PDL1,PDL2,PDL3;
    wire [7:0] reg_wr_data,reg_rd_data,reg_paddle_0,reg_paddle_1,reg_paddle_2,reg_paddle_3;
    wire [6:0] reg_kbd_data;
    wire reg_sw0,reg_sw1,reg_sw2,reg_kbd_akd;
    wire reg_wr_pending_set,reg_rd_pending_clr,reg_kbd_pending_clr;
    wire reg_wr_pending_state,reg_rd_pending_state,reg_kbd_pending_state;
    wire [7:0] io_rdata;
    wire io_select_n;
    apple_system_io u_io (
        .clk(clk),.reset_n(core_reset_n),.cpu_fall_ce(fall),.rw(sys_rw),
        .C0XX_N(C0XX_N),.address(sys_addr[7:0]),
        .KBD_AKD_IN(reg_kbd_akd),.VIDEO_VLB(~v_blanking),.CAS_IN(CAS_IN),
        .SW0(reg_sw0),.SW1(reg_sw1),.SW2(reg_sw2),
        .PDL0(PDL0),.PDL1(PDL1),.PDL2(PDL2),.PDL3(PDL3),
        .DHIRES_state_n(DHIRES_state_n),.PDL_STROBE_n(PDL_STROBE_n),
        .KBDSEL_n(KBDSEL_n),.C01X_N(C01X_N),.C010_N(C010_N),.C06X_N(C06X_N),.IOMEM_N(IOMEM_N),
        .D7_c01x(D7_c01x),.D7_c06x(D7_c06x),.CAS_OUT(CAS_OUT),.SPK_OUT(SPK_OUT),
        .EXP16_BANK(EXP16_BANK),.EXP16_RAM(EXP16_RAM),.EXP16_WRITE(EXP16_WRITE),
        .SW_RAMRD(SW_RAMRD),.SW_RAMWR(SW_RAMWR),.SW_SLOTXROM(SW_SLOTXROM),
        .SW_SLOT3ROM(SW_SLOT3ROM),.SW_ALTZP(SW_ALTZP),.SW_80STORE(SW_80STORE),
        .SW_PAGE2(page2_raw),.SW_HIRES(SW_HIRES),.SW_TEXT(SW_TEXT),.SW_MIXED(SW_MIXED),
        .SW_80COL(SW_80COL),.SW_ALTCHAR(SW_ALTCHAR),.AN0(AN0),.AN1(AN1),.AN2(AN2),.AN3(AN3),
        .rgb_mode(rgb_mode)
    );
    apple_system_iomem u_iomem (
        .RESET(core_reset_n),.clk(clk),.cpu_rise_ce(rise),.CPU_RW(sys_rw),
        .ADDR(sys_addr[1:0]),.D7_c01x(D7_c01x),.D7_c06x(D7_c06x),.AN3(AN3),
        .C01X_N(C01X_N),.C010_N(C010_N),.C06X_N(C06X_N),.IOMEM_N(IOMEM_N),.KBDSEL_n(KBDSEL_n),
        .DHIRES_state_n(DHIRES_state_n),.dbus_in(sys_wdata),.dbus_out(io_rdata),
        .dbus_en(io_select_n),.reg_wr_data(reg_wr_data),.reg_kbd_data(reg_kbd_data),
        .reg_rd_data(reg_rd_data),.reg_wr_pending_set(reg_wr_pending_set),
        .reg_rd_pending_clr(reg_rd_pending_clr),.reg_kbd_pending_clr(reg_kbd_pending_clr),
        .reg_wr_pending_state(reg_wr_pending_state),.reg_rd_pending_state(reg_rd_pending_state),
        .reg_kbd_pending_state(reg_kbd_pending_state)
    );
    // Passive CPU bus recorder. Neither SPI readout nor snapshot changes
    // the CPU/MMU/mailbox. Only completed CPU transactions are recorded;
    // internal cycles and DMA accesses cannot masquerade as instructions.
    wire [7:0] debug_index;
    wire debug_snapshot;
    reg [7:0] debug_data;
    wire debug_vpb = debug_cpu_state[8];
    wire debug_bus_error = debug_cpu_state[9];
    // sys_done is a one-master-clock completion pulse, typically well
    // before the falling CPU edge. Retain it until that cycle retires.
    reg debug_response_seen;
    wire debug_commit = fall && !dma_cpu_sel && core_bus_selected &&
                        (debug_response_seen || core_done) &&
                        (!core_rw || core_rdata_valid);
    always @(posedge clk) begin
        if (!core_reset_n || physical_rise || physical_fall)
            debug_response_seen <= 1'b0;
        else if (core_done && !dma_cpu_sel)
            debug_response_seen <= 1'b1;
    end
    reg [31:0] debug_irq_trace [0:31];
    reg [31:0] debug_recent_trace [0:15];
    reg [31:0] snap_irq_trace [0:31];
    reg [31:0] snap_recent_trace [0:15];
    reg [7:0] debug_header [0:31];
    reg [5:0] debug_irq_count, snap_irq_count;
    reg [4:0] debug_recent_count, snap_recent_count;
    reg [3:0] debug_recent_head, snap_recent_head;
    reg debug_capture, debug_irq_d;
    reg [15:0] debug_last_pc, debug_vector_addr, debug_vector_word;
    reg [7:0] debug_last_opcode;
    reg [15:0] debug_irq_edges, debug_vector_pulls;
    reg [31:0] debug_bus_count;
    wire [7:0] debug_map = {SW_SLOT3ROM,SW_SLOTXROM,SW_RAMWR,SW_RAMRD,
                            EXP16_BANK,EXP16_WRITE,EXP16_RAM,SW_ALTZP};
    wire [7:0] debug_flags = {2'b00,EXP16_RAM,SW_ALTZP,
                             !core_irq_n,!debug_vpb,core_m1,core_rw};
    wire [31:0] debug_entry = {debug_flags,
                           core_rw ? core_rdata : core_wdata,core_addr};
    wire [4:0] debug_irq_offset = debug_index[6:2] - 5'd8;
    wire [3:0] debug_recent_offset = debug_index[5:2] - 4'd8;
    wire [3:0] debug_recent_index = snap_recent_head -
                                      snap_recent_count[3:0] + debug_recent_offset;
    reg [31:0] debug_word;
    integer di;

    always @(posedge clk) begin
        if (!core_reset_n) begin
            debug_irq_d <= 1'b1;
            debug_capture <= 1'b0;
            debug_irq_count <= 6'd0;
            debug_recent_count <= 5'd0;
            debug_recent_head <= 4'd0;
            debug_last_pc <= 16'd0;
            debug_last_opcode <= 8'd0;
            debug_vector_addr <= 16'd0;
            debug_vector_word <= 16'd0;
            debug_irq_edges <= 16'd0;
            debug_vector_pulls <= 16'd0;
            debug_bus_count <= 32'd0;
        end else begin
            debug_irq_d <= core_irq_n;
            if (debug_irq_d && !core_irq_n) begin
                debug_irq_count <= 6'd0;
                debug_capture <= 1'b1;
                debug_irq_edges <= debug_irq_edges + 1'b1;
            end else if (debug_commit && debug_capture) begin
                debug_irq_trace[debug_irq_count[4:0]] <= debug_entry;
                debug_irq_count <= debug_irq_count + 1'b1;
                if (debug_irq_count == 6'd31)
                    debug_capture <= 1'b0;
            end
            if (debug_commit) begin
                debug_bus_count <= debug_bus_count + 1'b1;
                debug_recent_trace[debug_recent_head] <= debug_entry;
                debug_recent_head <= debug_recent_head + 1'b1;
                if (debug_recent_count != 5'd16)
                    debug_recent_count <= debug_recent_count + 1'b1;
                if (core_m1 && core_rw) begin
                    debug_last_pc <= core_addr;
                    debug_last_opcode <= core_rdata;
                end
                if (!debug_vpb && core_rw) begin
                    debug_vector_pulls <= debug_vector_pulls + 1'b1;
                    if (!core_addr[0]) begin
                        debug_vector_addr <= core_addr;
                        debug_vector_word <= {8'd0,core_rdata};
                    end else
                        debug_vector_word[15:8] <= core_rdata;
                end
            end
        end
    end

    // Atomic, stable snapshot: copy the trace ring and counters on a
    // single master edge, then let the RP2040 read them at its own pace.
    always @(posedge clk) begin
        if (!core_reset_n) begin
            snap_irq_count <= 6'd0;
            snap_recent_count <= 5'd0;
            snap_recent_head <= 4'd0;
            for (di=0; di<32; di=di+1)
                debug_header[di] <= 8'd0;
        end else if (debug_snapshot) begin
            snap_irq_count <= debug_irq_count;
            snap_recent_count <= debug_recent_count;
            snap_recent_head <= debug_recent_head;
            for (di=0; di<32; di=di+1)
                snap_irq_trace[di] <= debug_irq_trace[di];
            for (di=0; di<16; di=di+1)
                snap_recent_trace[di] <= debug_recent_trace[di];
            debug_header[0] <= 8'hD1;
            debug_header[1] <= {core_rw,core_valid,boot_active,!core_reset_n,
                               core_halted,cpu_ready,debug_bus_error,!core_irq_n};
            debug_header[2] <= core_addr[7:0];
            debug_header[3] <= core_addr[15:8];
            debug_header[4] <= debug_cpu_state[7:0];
            debug_header[5] <= debug_last_pc[7:0];
            debug_header[6] <= debug_last_pc[15:8];
            debug_header[7] <= debug_last_opcode;
            debug_header[8] <= debug_bus_count[7:0];
            debug_header[9] <= debug_bus_count[15:8];
            debug_header[10] <= debug_bus_count[23:16];
            debug_header[11] <= debug_bus_count[31:24];
            debug_header[12] <= debug_irq_edges[7:0];
            debug_header[13] <= debug_irq_edges[15:8];
            debug_header[14] <= debug_vector_addr[7:0];
            debug_header[15] <= debug_vector_addr[15:8];
            debug_header[16] <= debug_vector_word[7:0];
            debug_header[17] <= debug_vector_word[15:8];
            debug_header[18] <= debug_vector_pulls[7:0];
            debug_header[19] <= debug_vector_pulls[15:8];
            debug_header[20] <= {2'b00,debug_irq_count};
            debug_header[21] <= {3'b000,debug_recent_count};
            debug_header[22] <= debug_map;
            for (di=23; di<32; di=di+1)
                debug_header[di] <= 8'd0;
        end
    end

    always @(*) begin
        debug_word = 32'd0;
        debug_data = 8'hFF;
        if (debug_index < 8'd32)
            debug_data = debug_header[debug_index[4:0]];
        else if (debug_index < 8'd160) begin
            if ({1'b0,debug_irq_offset} < snap_irq_count)
                debug_word = snap_irq_trace[debug_irq_offset];
            case (debug_index[1:0])
                2'd0: debug_data = debug_word[7:0];
                2'd1: debug_data = debug_word[15:8];
                2'd2: debug_data = debug_word[23:16];
                2'd3: debug_data = debug_word[31:24];
            endcase
        end else if (debug_index < 8'd224) begin
            if ({1'b0,debug_recent_offset} < snap_recent_count)
                debug_word = snap_recent_trace[debug_recent_index];
            case (debug_index[1:0])
                2'd0: debug_data = debug_word[7:0];
                2'd1: debug_data = debug_word[15:8];
                2'd2: debug_data = debug_word[23:16];
                2'd3: debug_data = debug_word[31:24];
            endcase
        end
    end

    apple_system_spi u_spi (
        .reset(reset_n),.clk(clk),.cpu_rise_ce(rise),.cpu_fall_ce(physical_fall),
        .cpu_reset_n(core_reset_n),.cpu_reset_request(cpu_reset_request),
        .cpu_irq_n(spi_irq_n),.v_blanking(v_blanking),
        .spi_cs(spi_cs),.spi_clk(spi_clk),.spi_mosi(spi_mosi),.spi_miso(spi_miso),
        .reg_wr_data(reg_wr_data),.reg_rd_data(reg_rd_data),.reg_kbd_data(reg_kbd_data),
        .reg_kbd_akd(reg_kbd_akd),
        .reg_paddle_0(reg_paddle_0),.reg_paddle_1(reg_paddle_1),
        .reg_paddle_2(reg_paddle_2),.reg_paddle_3(reg_paddle_3),
        .reg_sw0(reg_sw0),.reg_sw1(reg_sw1),.reg_sw2(reg_sw2),
        .reg_wr_pending_set(reg_wr_pending_set),.reg_rd_pending_clr(reg_rd_pending_clr),
        .reg_kbd_pending_clr(reg_kbd_pending_clr),.reg_wr_pending_state(reg_wr_pending_state),
        .reg_rd_pending_state(reg_rd_pending_state),.reg_kbd_pending_state(reg_kbd_pending_state),
        .dma_addr_l     (dma_addr_l),
        .dma_addr_h     (dma_addr_h),
        .dma_addr_bank  (dma_addr_bank),
        .dma_data_in    (dma_data_in),
        .dma_control    (dma_control),
        .dma_control_wr (dma_control_wr),
        .dma_data_out   (dma_data_out),
        .dma_status     (dma_status),
        .debug_index(debug_index),.debug_snapshot(debug_snapshot),.debug_data(debug_data)
    );

    wire [7:0] sd_rdata;
    wire sd_bus_cs;
    // Separate wires from the RP2040 transport. Use the untranslated CPU
    // map (also for CPU-mapped DMA), never the direct-memory DMA address.
    // With divider >=3 the board has at least four master clocks per half bit.
    spi_sdcard_block #(.CLOCK_HZ(CLOCK_HZ), .MIN_SPI_DIVIDER(16'd3)) u_sdcard (
        .clk(clk),.reset_n(reset_n),.C0XX_N(C0XX_N | ~reset_n | ~sys_selected),
        .cpu_phi(rise),.cpu_addr({8'd0,sys_addr}),.cpu_rw(sys_rw),.cpu_wdata(sys_wdata),
        .cpu_rdata(sd_rdata),.spi_bus_cs(sd_bus_cs),.sd_card_detect_n(sd_card_detect_n),
        .m_spi_miso(sd_spi_miso),.m_spi_mosi(sd_spi_mosi),
        .m_spi_sclk(sd_spi_sclk),.m_spi_cs(sd_spi_cs_n)
    );

    // The paddle comparator runs on physical time, not executed cycles.
    // Suppress a held/idle address when no CPU-side master is active.
    wire paddle_strobe_n = PDL_STROBE_n | ~sys_selected;

    apple_system_paddle #(.CLOCK_HZ(CLOCK_HZ)) u_paddle (
        .clk(clk),.cpu_rise_ce(physical_rise),.RESET(reset_n),.PDL_STROBE_n(paddle_strobe_n),
        .PDL_VALUE_0(reg_paddle_0),.PDL_VALUE_1(reg_paddle_1),
        .PDL_VALUE_2(reg_paddle_2),.PDL_VALUE_3(reg_paddle_3),
        .PDL0(PDL0),.PDL1(PDL1),.PDL2(PDL2),.PDL3(PDL3)
    );
    // Snapshot ownership at rise; local reads never use the bridge's
    // deselected-slot completion. Memory responses are retained until the
    // next rise so the CPU can sample at the end of the high phase.
    reg memory_cycle, read_cycle, boot_read_pending;
    always @(posedge clk) begin
        if (!core_reset_n) begin
            memory_cycle <= 1'b0;
            boot_read_pending <= 1'b0;
            read_cycle <= 1'b0;
            sys_rdata <= 8'd0;
            sys_rdata_valid <= 1'b0;
            sys_done <= 1'b0;
        end else begin
            sys_done <= 1'b0;
            if (rise) begin
                memory_cycle <= !sys_sdram_n;
                boot_read_pending <= boot_rom_select;
                read_cycle <= sys_rw;
                sys_rdata_valid <= 1'b0;
                if (sys_sdram_n && !boot_rom_select) begin
                    // Capture the SD buffer byte before this edge advances its pointer.
                    sys_rdata <= sd_bus_cs ? sd_rdata : !io_select_n ? io_rdata : 8'h00;
                    sys_rdata_valid <= sys_rw;
                    sys_done <= 1'b1;
                end
            end else if (physical_rise && core_selected && !core_valid) begin
                // Internal CPU cycle: no memory, PROM or local IO transaction.
                // Discard stale read-valid so a later cycle cannot consume it.
                memory_cycle <= 1'b0;
                boot_read_pending <= 1'b0;
                read_cycle <= 1'b0;
                sys_rdata_valid <= 1'b0;
            end else if (boot_read_pending) begin
                sys_rdata <= boot_instruction;
                sys_rdata_valid <= 1'b1;
                sys_done <= 1'b1;
                boot_read_pending <= 1'b0;
            end else if (memory_cycle && cpu_done) begin
                if (!read_cycle || cpu_rdata_valid) begin
                    if (read_cycle) sys_rdata <= cpu_rdata;
                    sys_rdata_valid <= read_cycle;
                    sys_done <= 1'b1;
                    memory_cycle <= 1'b0;
                end
            end
        end
    end
endmodule
