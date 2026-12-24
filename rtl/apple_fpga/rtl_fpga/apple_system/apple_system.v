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
    // Digital colour output is enabled; text is forced monochrome in VGA.
    assign color_enable = 1'b1;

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
        .SW_80COL(SW_80COL),.SW_ALTCHAR(SW_ALTCHAR),.AN0(AN0),.AN1(AN1),.AN2(AN2),.AN3(AN3)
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
        .dma_status     (dma_status)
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
