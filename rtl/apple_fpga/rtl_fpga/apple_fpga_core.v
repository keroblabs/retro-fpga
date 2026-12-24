// Production Apple FPGA subsystem: interconnect only.
// The CPU core and external IOMEM controller remain outside this boundary.
module apple_fpga_core #(
    parameter integer CLOCK_HZ         = 100_700_000,
    parameter [11:0]  BORDER_RGB       = 12'h000,
    parameter         BOOT_ROM_FILE    = "apple_system/boot_rom.hex",
    parameter         CHAR_ROM_FILE    = "apple_vga/charmap.hex",
    parameter integer POWERUP_DELAY_US = 655,
    parameter integer CAS_LATENCY      = 2,
    parameter integer T_REFI_NS        = 7812,
    parameter integer CACHE_INDEX_BITS = 8,
    parameter integer SPEED_GRADE      = 6
) (
    input  wire        clk,
    // Both synchronous and asynchronous reset consumers are intentional.
    /* verilator lint_off SYNCASYNCNET */
    input  wire        reset_n,
    /* verilator lint_on SYNCASYNCNET */

    // CPU interface and physical bus cadence.
    input  wire [15:0] core_addr,
    input  wire        core_rw,
    input  wire        core_m1,
    input  wire        core_valid,
    input  wire [7:0]  core_wdata,
    output wire [7:0]  core_rdata,
    output wire        core_rdata_valid,
    output wire        core_done,
    output wire        core_halt_request,
    input  wire        core_halted,
    output wire        cpu_clk,
    output wire        cpu_rise_ce,
    output wire        cpu_fall_ce,
    output wire        cpu_ready,
    output wire        core_reset_n,
    output wire        core_irq_n,
    input  wire [9:0]  debug_cpu_state, // bus error, VPB, address bank

    // IOMEM transport and Apple peripheral signals.
    input  wire        spi_cs,
    input  wire        spi_clk,
    input  wire        spi_mosi,
    output wire        spi_miso,
    input  wire        sd_card_detect_n, sd_spi_miso,
    output wire        sd_spi_mosi, sd_spi_sclk, sd_spi_cs_n,
    input  wire        CAS_IN,
    output wire        CAS_OUT,
    output wire        SPK_OUT,
    output wire        AN0,
    output wire        AN1,
    output wire        AN2,
    output wire        AN3,

    // VGA output and timing diagnostics.
    output wire [3:0]  vga_r,
    output wire [3:0]  vga_g,
    output wire [3:0]  vga_b,
    output wire        vga_hsync_n,
    output wire        vga_vsync_n,
    output wire        vga_de,
    output wire        vga_pixel_ce,
    output wire        v_blanking,
    output wire        video_underrun,
    output wire        fetch_error,

    // Physical SDRAM interface and controller diagnostics.
    inout  wire [31:0] SD_data,
    output wire [12:0] SD_addr,
    output wire [3:0]  SD_dqm,
    output wire [1:0]  SD_ba,
    output wire        SD_cs,
    output wire        SD_we,
    output wire        SD_ras,
    output wire        SD_cas,
    output wire        SD_ready,
    output wire        SD_clk,
    output wire        SD_cke,
    output wire        phase_ready,
    output wire        phase_overrun,
    output wire        DEBUG_refresh,
    output wire        DEBUG_active
);
    // Translated logical memory bus: no address shuffle at this boundary.
    wire [23:0] cpu_addr;
    wire        cpu_sdram_n, cpu_rw, cpu_m1;
    wire [7:0]  cpu_wdata, cpu_rdata;
    wire        cpu_rdata_valid, cpu_done;

    // All video controls originate in the Apple IOU/MMU.
    wire SW_TEXT, SW_MIXED, SW_PAGE2, SW_HIRES;
    wire SW_ALTCHAR, SW_80COL, dhires_enable, color_enable;

    apple_system #(
        .CLOCK_HZ         (CLOCK_HZ),
        .BOOT_ROM_FILE    (BOOT_ROM_FILE)
    ) u_system (
        .clk              (clk),
        .reset_n          (reset_n),
        .cpu_ready        (cpu_ready),
        .core_reset_n     (core_reset_n),
        .core_irq_n       (core_irq_n),
        .debug_cpu_state  (debug_cpu_state),
        .cpu_rise_ce      (cpu_rise_ce),
        .cpu_fall_ce      (cpu_fall_ce),
        .core_addr        (core_addr),
        .core_rw          (core_rw),
        .core_m1          (core_m1),
        .core_valid       (core_valid),
        .core_wdata       (core_wdata),
        .core_rdata       (core_rdata),
        .core_rdata_valid (core_rdata_valid),
        .core_done        (core_done),
        .core_halt_request(core_halt_request),
        .core_halted      (core_halted),
        .cpu_addr         (cpu_addr),
        .cpu_sdram_n      (cpu_sdram_n),
        .cpu_rw           (cpu_rw),
        .cpu_m1           (cpu_m1),
        .cpu_wdata        (cpu_wdata),
        .cpu_rdata        (cpu_rdata),
        .cpu_rdata_valid  (cpu_rdata_valid),
        .cpu_done         (cpu_done),
        .SW_TEXT          (SW_TEXT),
        .SW_MIXED         (SW_MIXED),
        .SW_PAGE2         (SW_PAGE2),
        .SW_HIRES         (SW_HIRES),
        .SW_ALTCHAR       (SW_ALTCHAR),
        .SW_80COL         (SW_80COL),
        .dhires_enable    (dhires_enable),
        .color_enable     (color_enable),
        .v_blanking       (v_blanking),
        .spi_cs           (spi_cs),
        .spi_clk          (spi_clk),
        .spi_mosi         (spi_mosi),
        .spi_miso         (spi_miso),
        .sd_card_detect_n (sd_card_detect_n),
        .sd_spi_miso      (sd_spi_miso),
        .sd_spi_mosi      (sd_spi_mosi),
        .sd_spi_sclk      (sd_spi_sclk),
        .sd_spi_cs_n      (sd_spi_cs_n),
        .CAS_IN           (CAS_IN),
        .CAS_OUT          (CAS_OUT),
        .SPK_OUT          (SPK_OUT),
        .AN0              (AN0),
        .AN1              (AN1),
        .AN2              (AN2),
        .AN3              (AN3)
    );

    apple_vga_memory #(
        .CLOCK_HZ         (CLOCK_HZ),
        .BORDER_RGB       (BORDER_RGB),
        .CHAR_ROM_FILE    (CHAR_ROM_FILE),
        .POWERUP_DELAY_US (POWERUP_DELAY_US),
        .CAS_LATENCY      (CAS_LATENCY),
        .T_REFI_NS        (T_REFI_NS),
        .CACHE_INDEX_BITS (CACHE_INDEX_BITS),
        .SPEED_GRADE      (SPEED_GRADE)
    ) u_memory (
        .clk              (clk),
        .reset_n          (reset_n),
        .SW_TEXT          (SW_TEXT),
        .SW_MIXED         (SW_MIXED),
        .SW_PAGE2         (SW_PAGE2),
        .SW_HIRES         (SW_HIRES),
        .SW_ALTCHAR       (SW_ALTCHAR),
        .SW_80COL         (SW_80COL),
        .dhires_enable    (dhires_enable),
        .color_enable     (color_enable),
        .cpu_clk          (cpu_clk),
        .cpu_rise_ce      (cpu_rise_ce),
        .cpu_fall_ce      (cpu_fall_ce),
        .cpu_ready        (cpu_ready),
        .cpu_addr         (cpu_addr),
        .cpu_sdram_n      (cpu_sdram_n),
        .cpu_rw           (cpu_rw),
        .cpu_m1           (cpu_m1),
        .cpu_wdata        (cpu_wdata),
        .cpu_rdata        (cpu_rdata),
        .cpu_rdata_valid  (cpu_rdata_valid),
        .cpu_done         (cpu_done),
        .phase_ready      (phase_ready),
        .phase_overrun    (phase_overrun),
        .vga_r            (vga_r),
        .vga_g            (vga_g),
        .vga_b            (vga_b),
        .vga_hsync_n      (vga_hsync_n),
        .vga_vsync_n      (vga_vsync_n),
        .vga_de           (vga_de),
        .vga_pixel_ce     (vga_pixel_ce),
        .v_blanking       (v_blanking),
        .video_underrun   (video_underrun),
        .fetch_error      (fetch_error),
        .SD_data          (SD_data),
        .SD_addr          (SD_addr),
        .SD_dqm           (SD_dqm),
        .SD_ba            (SD_ba),
        .SD_cs            (SD_cs),
        .SD_we            (SD_we),
        .SD_ras           (SD_ras),
        .SD_cas           (SD_cas),
        .SD_ready         (SD_ready),
        .SD_clk           (SD_clk),
        .SD_cke           (SD_cke),
        .DEBUG_refresh    (DEBUG_refresh),
        .DEBUG_active     (DEBUG_active)
    );
endmodule
