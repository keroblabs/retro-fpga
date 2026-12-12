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
    // CPU core side: stable from before rise through fall.
    input wire [15:0] core_addr,
    input wire core_rw, core_m1,
    input wire [7:0] core_wdata,
    output reg [7:0] core_rdata,
    output reg core_rdata_valid, core_done,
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
    input wire CAS_IN,
    output wire CAS_OUT, SPK_OUT, AN0, AN1, AN2, AN3
);
    wire rise = cpu_ready & cpu_rise_ce;
    reg cycle_started;
    wire fall = cpu_ready & cpu_fall_ce & cycle_started;
    // Ignore the partial CPU phase in which SDRAM first asserts ready.
    always @(posedge clk) begin
        if (!reset_n) cycle_started <= 1'b0;
        else if (rise) cycle_started <= 1'b1;
        else if (cpu_fall_ce) cycle_started <= 1'b0;
    end
    reg boot_active;
    wire boot_rom_select=boot_active & core_rw & (&core_addr[15:8]);
    wire boot_exit_select=boot_active & ~core_rw & (core_addr==16'hc046);
    wire [7:0] boot_instruction;
    // Synchronous FPGA ROM: capture address at rise, consume q one
    // master edge later. The CPU has the rest of its high phase to sample.
    prom #(.DATA_WIDTH(8),.DEPTH(256),.INIT_FILE(BOOT_ROM_FILE)) u_boot (
        .clock(clk),.rdaddress(core_addr[7:0]),
        .rden(rise & boot_rom_select),.q(boot_instruction)
    );
    always @(posedge clk) begin
        if (!reset_n) boot_active <= 1'b1;
        else if (fall && boot_exit_select) boot_active <= 1'b0;
    end

    wire mmu_sdram_n, C0XX_N;
    wire SW_RAMRD,SW_RAMWR,SW_SLOTXROM,SW_SLOT3ROM,SW_ALTZP,SW_80STORE,page2_raw;
    wire EXP16_BANK,EXP16_RAM,EXP16_WRITE;
    apple_system_mmu u_mmu (
        .clk(clk),.reset_n(reset_n),.cpu_fall_ce(fall),.address(core_addr),
        .rw(core_rw),.C073_BANK_DATA(core_wdata[3:0]),.boot_active(boot_active),
        .EXP16_BANK(EXP16_BANK),.EXP16_RAM(EXP16_RAM),.EXP16_WRITE(EXP16_WRITE),
        .SW_RAMRD(SW_RAMRD),.SW_RAMWR(SW_RAMWR),.SW_80STORE(SW_80STORE),
        .SW_HIRES(SW_HIRES),.SW_PAGE2(page2_raw),.SW_ALTZP(SW_ALTZP),
        .SW_SLOTXROM(SW_SLOTXROM),.SW_SLOT3ROM(SW_SLOT3ROM),
        .cpu_addr(cpu_addr),.cpu_sdram_n(mmu_sdram_n),.C0XX_N(C0XX_N)
    );
    assign cpu_sdram_n = mmu_sdram_n | boot_rom_select | boot_exit_select | ~cpu_ready;
    assign cpu_rw = core_rw;
    assign cpu_m1 = core_m1;
    assign cpu_wdata = core_wdata;
    // Raw PAGE2 remains visible to MMU/status, but 80STORE forces video page 1.
    assign SW_PAGE2 = page2_raw & ~SW_80STORE;
    // Match the established CPLD C video observer for graphics width.
    assign dhires_enable = SW_80COL & (~SW_HIRES | ~AN3);
    // Digital colour output is enabled; text is forced monochrome in VGA.
    assign color_enable = 1'b1;

    wire DHIRES_state_n,PDL_STROBE_n,KBDSEL_n,C01X_N,C06X_N,C0FX_N;
    wire D7_c01x,D7_c06x,PDL0,PDL1,PDL2,PDL3;
    wire [7:0] reg_wr_data,reg_rd_data,reg_paddle_0,reg_paddle_1,reg_paddle_2,reg_paddle_3;
    wire [6:0] reg_kbd_data;
    wire reg_sw0,reg_sw1,reg_sw2;
    wire reg_wr_pending_set,reg_rd_pending_clr,reg_kbd_pending_clr;
    wire reg_wr_pending_state,reg_rd_pending_state,reg_kbd_pending_state;
    wire [7:0] io_rdata;
    wire io_select_n;
    apple_system_io u_io (
        .clk(clk),.reset_n(reset_n),.cpu_fall_ce(fall),.rw(core_rw),
        .C0XX_N(C0XX_N),.address(core_addr[7:0]),
        .KBD_PENDING_IN(reg_kbd_pending_state),.VIDEO_VLB(~v_blanking),.CAS_IN(CAS_IN),
        .SW0(reg_sw0),.SW1(reg_sw1),.SW2(reg_sw2),
        .PDL0(PDL0),.PDL1(PDL1),.PDL2(PDL2),.PDL3(PDL3),
        .DHIRES_state_n(DHIRES_state_n),.PDL_STROBE_n(PDL_STROBE_n),
        .KBDSEL_n(KBDSEL_n),.C01X_N(C01X_N),.C06X_N(C06X_N),.C0FX_N(C0FX_N),
        .D7_c01x(D7_c01x),.D7_c06x(D7_c06x),.CAS_OUT(CAS_OUT),.SPK_OUT(SPK_OUT),
        .EXP16_BANK(EXP16_BANK),.EXP16_RAM(EXP16_RAM),.EXP16_WRITE(EXP16_WRITE),
        .SW_RAMRD(SW_RAMRD),.SW_RAMWR(SW_RAMWR),.SW_SLOTXROM(SW_SLOTXROM),
        .SW_SLOT3ROM(SW_SLOT3ROM),.SW_ALTZP(SW_ALTZP),.SW_80STORE(SW_80STORE),
        .SW_PAGE2(page2_raw),.SW_HIRES(SW_HIRES),.SW_TEXT(SW_TEXT),.SW_MIXED(SW_MIXED),
        .SW_80COL(SW_80COL),.SW_ALTCHAR(SW_ALTCHAR),.AN0(AN0),.AN1(AN1),.AN2(AN2),.AN3(AN3)
    );
    apple_system_iomem u_iomem (
        .RESET(reset_n),.clk(clk),.cpu_rise_ce(rise),.CPU_RW(core_rw),
        .ADDR(core_addr[1:0]),.D7_c01x(D7_c01x),.D7_c06x(D7_c06x),.AN3(AN3),
        .C01X_N(C01X_N),.C06X_N(C06X_N),.C0FX_N(C0FX_N),.KBDSEL_n(KBDSEL_n),
        .DHIRES_state_n(DHIRES_state_n),.dbus_in(core_wdata),.dbus_out(io_rdata),
        .dbus_en(io_select_n),.reg_wr_data(reg_wr_data),.reg_kbd_data(reg_kbd_data),
        .reg_rd_data(reg_rd_data),.reg_wr_pending_set(reg_wr_pending_set),
        .reg_rd_pending_clr(reg_rd_pending_clr),.reg_kbd_pending_clr(reg_kbd_pending_clr),
        .reg_wr_pending_state(reg_wr_pending_state),.reg_rd_pending_state(reg_rd_pending_state),
        .reg_kbd_pending_state(reg_kbd_pending_state)
    );
    apple_system_spi u_spi (
        .reset(reset_n),.clk(clk),.cpu_rise_ce(rise),.cpu_fall_ce(fall),
        .spi_cs(spi_cs),.spi_clk(spi_clk),.spi_mosi(spi_mosi),.spi_miso(spi_miso),
        .reg_wr_data(reg_wr_data),.reg_rd_data(reg_rd_data),.reg_kbd_data(reg_kbd_data),
        .reg_paddle_0(reg_paddle_0),.reg_paddle_1(reg_paddle_1),
        .reg_paddle_2(reg_paddle_2),.reg_paddle_3(reg_paddle_3),
        .reg_sw0(reg_sw0),.reg_sw1(reg_sw1),.reg_sw2(reg_sw2),
        .reg_wr_pending_set(reg_wr_pending_set),.reg_rd_pending_clr(reg_rd_pending_clr),
        .reg_kbd_pending_clr(reg_kbd_pending_clr),.reg_wr_pending_state(reg_wr_pending_state),
        .reg_rd_pending_state(reg_rd_pending_state),.reg_kbd_pending_state(reg_kbd_pending_state)
    );
    apple_system_paddle #(.CLOCK_HZ(CLOCK_HZ)) u_paddle (
        .clk(clk),.cpu_rise_ce(rise),.RESET(reset_n),.PDL_STROBE_n(PDL_STROBE_n),
        .PDL_VALUE_0(reg_paddle_0),.PDL_VALUE_1(reg_paddle_1),
        .PDL_VALUE_2(reg_paddle_2),.PDL_VALUE_3(reg_paddle_3),
        .PDL0(PDL0),.PDL1(PDL1),.PDL2(PDL2),.PDL3(PDL3)
    );
    // Snapshot ownership at rise; local reads never use the bridge's
    // deselected-slot completion. Memory responses are retained until the
    // next rise so the CPU can sample at the end of the high phase.
    reg memory_cycle, read_cycle, boot_read_pending;
    always @(posedge clk) begin
        if (!reset_n) begin
            memory_cycle <= 1'b0;
            boot_read_pending <= 1'b0;
            read_cycle <= 1'b0;
            core_rdata <= 8'd0;
            core_rdata_valid <= 1'b0;
            core_done <= 1'b0;
        end else begin
            core_done <= 1'b0;
            if (rise) begin
                memory_cycle <= !cpu_sdram_n;
                boot_read_pending <= boot_rom_select;
                read_cycle <= core_rw;
                core_rdata_valid <= 1'b0;
                if (cpu_sdram_n && !boot_rom_select) begin
                    core_rdata <= !io_select_n ? io_rdata : 8'h00;
                    core_rdata_valid <= core_rw;
                    core_done <= 1'b1;
                end
            end else if (boot_read_pending) begin
                core_rdata <= boot_instruction;
                core_rdata_valid <= 1'b1;
                core_done <= 1'b1;
                boot_read_pending <= 1'b0;
            end else if (memory_cycle && cpu_done) begin
                if (!read_cycle || cpu_rdata_valid) begin
                    if (read_cycle) core_rdata <= cpu_rdata;
                    core_rdata_valid <= read_cycle;
                    core_done <= 1'b1;
                    memory_cycle <= 1'b0;
                end
            end
        end
    end
endmodule
