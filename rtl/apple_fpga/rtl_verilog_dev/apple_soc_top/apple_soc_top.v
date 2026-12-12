// Apple IIe SoC. All logic, including P65C816, uses the master clock.
// CPU bus requests start on the high half-phase and retire on cpu_fall_ce.
module apple_soc_top #(
    parameter integer   CLOCK_HZ         = 100_700_000,
    parameter [11:0]    BORDER_RGB       = 12'h000,
    parameter           CHAR_ROM_FILE    = "verilog/apple_vga/charmap.hex",
    parameter           BOOT_ROM_FILE    = "verilog/apple_vga/bootrom.hex",
    parameter integer   POWERUP_DELAY_US = 655,
    parameter integer   CAS_LATENCY      = 2,
    parameter integer   T_REFI_NS        = 7812,
    parameter integer   CACHE_INDEX_BITS = 8,
    parameter integer   SPEED_GRADE      = 6
) (
    input wire          clk,
    input wire          reset_n,
    input wire          irq_n,
    input wire          nmi_n,
    input wire          abort_n,
    input wire          color_enable,
    input wire [3:0]    mem_instance,

    output wire         cas_sig_out,
    output wire         speaker_out,
    input wire          cas_sig_in,
    input wire          button_0_in,
    input wire          button_1_in,
    input wire          button_2_in,
    input wire          paddle_0_in,
    input wire          paddle_1_in,
    input wire          paddle_2_in,
    input wire          paddle_3_in,

    input wire          sd_card_detect_n,
    input wire          m_spi_miso,
    output wire         m_spi_mosi,
    output wire         m_spi_sclk,
    output wire         m_spi_cs,
    input wire          uart_rx_pin_i,
    output wire         uart_tx_pin_o,
    output wire         uart_rx_irq_o,
    output wire         uart_tx_irq_o,
    output wire         uart_rx_clock_o,
    output wire         uart_tx_clock_o,

    output wire [3:0]   vga_r,
    output wire [3:0]   vga_g,
    output wire [3:0]   vga_b,
    output wire         vga_hsync_n,
    output wire         vga_vsync_n,
    output wire         vga_de,
    output wire         vga_pixel_ce,
    output wire         v_blanking,
    output wire         video_underrun,
    output wire         fetch_error,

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
    output wire         DEBUG_active,

    // CPU observation and MMU decode. SDRAM_N is the raw address decode;
    // cpu_sdram_n also suppresses reset and VPA=VDA=0 internal cycles.
    output wire         cpu_clk,
    output wire         cpu_rise_ce,
    output wire         cpu_fall_ce,
    output wire         cpu_ready,
    output wire         cpu_ce,
    output wire         cpu_core_ready,
    output wire [23:0]  cpu_addr,
    output wire         cpu_rw,
    output wire         cpu_m1,
    output wire         cpu_vpa,
    output wire         cpu_vda,
    output wire         cpu_mlb,
    output wire         cpu_vpb,
    output wire [7:0]   cpu_wdata,
    output reg [7:0]    cpu_rdata,
    output wire [23:0]  mem_addr,
    output wire         SDRAM_N,
    output wire         cpu_sdram_n,
    output wire         C0XX_N,
    output wire         BOOTLDR_N,
    output wire         RAM_EN_N,
    output wire         ROM_EN_N,
    output wire         IOSEL_N,
    output wire         IOSTB_N,
    output wire         spi_bus_cs,
    output wire         uart_bus_cs,
    output wire         softsw_bus_cs,
    output wire         phase_ready,
    output wire         phase_overrun,
    output reg          cpu_bus_error,

    // Export raw switches, including complementary/otherwise unused states.
    output wire         SW_80STORE,
    output wire         SW_RAMRD,
    output wire         SW_RAMWRT,
    output wire         SW_INTCXROM,
    output wire         SW_ALTZP,
    output wire         SW_SLOTC3ROM,
    output wire         SW_INTC3ROM,
    output wire [6:0]   SW_BANK_SEL,
    output wire         SW_80COL,
    output wire         SW_ALTCHARSET,
    output wire         SW_TEXT,
    output wire         SW_MIXED,
    output wire         SW_PAGE2,
    output wire         SW_HIRES,
    output wire         SW_AN0,
    output wire         SW_AN1,
    output wire         SW_AN2,
    output wire         SW_DHIRES,
    output wire         SW_LCRAM,
    output wire         SW_LCBNK2,
    output wire         SW_LCWRT,
    output wire         SW_LC_PREWRITE,
    output wire         SW_BOOTLDR
);
    wire                cpu_reset_n         = reset_n && cpu_ready;
    (* ASYNC_REG = "TRUE" *)
    reg [1:0]           uart_reset_sync;
    wire                uart_reset_n        = uart_reset_sync[1];
    wire                cpu_valid           = cpu_vpa || cpu_vda;
    wire                cpu_phase           = cpu_ready && cpu_clk;
    reg                 previous_cpu_phase;
    reg                 cycle_complete;
    reg                 uart_read_pending,
                        boot_read_pending;
    wire                cpu_bus_accept      = cpu_phase && !previous_cpu_phase;
    wire                io_access           = cpu_ready && cpu_valid && !C0XX_N;
    wire                uart_selected       = io_access && (cpu_addr[7:2] == 6'h28);
    wire [7:0]          spi_rdata,
                        uart_rdata,
                        softsw_rdata,
                        boot_rdata,
                        memory_rdata;
    wire                memory_valid,
                        memory_done;
    // With 80STORE set, PAGE2 selects CPU MAIN/AUX rather than video page 2.
    wire                video_page2         = SW_PAGE2 && !SW_80STORE;

    assign cpu_sdram_n = SDRAM_N || !cpu_valid || !cpu_ready;
    // Both valid-address pins high identify an opcode fetch on the 65C816.
    assign cpu_m1      = cpu_vpa && cpu_vda;
    assign cpu_ce      = cpu_ready && cpu_fall_ce;
    assign uart_bus_cs = uart_selected && cpu_rw;

    // Keep the UART's synchronous reset separate from the asynchronous SoC
    // reset tree. Assertion clears both stages; release takes two CLK edges.
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) uart_reset_sync <= 2'b00;
        else          uart_reset_sync <= {uart_reset_sync[0], 1'b1};
    end

    P65C816 u_cpu (
        .CLK                    (clk),
        .RST_N                  (cpu_reset_n),
        .CE                     (cpu_ce),
        .RDY_IN                 (cycle_complete),
        .NMI_N                  (nmi_n),
        .IRQ_N                  (irq_n && !uart_rx_irq_o && !uart_tx_irq_o),
        .ABORT_N                (abort_n),
        .D_IN                   (cpu_rdata),
        .D_OUT                  (cpu_wdata),
        .A_OUT                  (cpu_addr),
        .WE_N                   (cpu_rw),
        .RDY_OUT                (cpu_core_ready),
        .VPA                    (cpu_vpa),
        .VDA                    (cpu_vda),
        .MLB                    (cpu_mlb),
        .VPB                    (cpu_vpb)
    );

    mmu_addr u_address (
        .CLK                    (clk),
        .ADDR                   (cpu_addr),
        .CPU_RW                 (cpu_rw),
        .PHI_0                  (cpu_bus_accept && cpu_valid),
        .RESET                  (reset_n),
        .EXP16_BANK             (SW_LCBNK2),
        .EXP16_WRITE            (SW_LCWRT),
        .EXP16_RAM              (SW_LCRAM),
        .SW_RAMRD               (SW_RAMRD),
        .SW_RAMWR               (SW_RAMWRT),
        .SW_80STORE             (SW_80STORE),
        .SW_HIRES               (SW_HIRES),
        .SW_PAGE2               (SW_PAGE2),
        .SW_ALTZP               (SW_ALTZP),
        .SW_SLOTXROM            (SW_INTCXROM),
        .SW_SLOT3ROM            (SW_SLOTC3ROM),
        .SW_BANK_SEL            (SW_BANK_SEL),
        .SW_BOOTLDR             (SW_BOOTLDR),
        .RAM_EN_N               (RAM_EN_N),
        .ROM_EN_N               (ROM_EN_N),
        .IOSEL_N                (IOSEL_N),
        .IOSTB_N                (IOSTB_N),
        .C0XX_N                 (C0XX_N),
        .BOOTLDR_N              (BOOTLDR_N),
        .SDRAM_N                (SDRAM_N),
        .MEM_ADDR_OUT           (mem_addr)
    );

    softswitch u_softswitch (
        .clk                    (clk),
        .reset_n                (reset_n),
        .cpu_addr               (cpu_addr[7:0]),
        .cpu_din                (cpu_wdata),
        .cpu_dout               (softsw_rdata),
        .cpu_rw                 (cpu_rw),
        .cpu_phi                (cpu_bus_accept && cpu_valid),
        .mem_dev_io             (io_access),
        .v_blanking             (v_blanking),
        .softsw_bus_cs          (softsw_bus_cs),
        .cas_sig_out            (cas_sig_out),
        .speaker_out            (speaker_out),
        .cas_sig_in             (cas_sig_in),
        .button_0_in            (button_0_in),
        .button_1_in            (button_1_in),
        .button_2_in            (button_2_in),
        .paddle_0_in            (paddle_0_in),
        .paddle_1_in            (paddle_1_in),
        .paddle_2_in            (paddle_2_in),
        .paddle_3_in            (paddle_3_in),
        .SW_80STORE             (SW_80STORE),
        .SW_RAMRD               (SW_RAMRD),
        .SW_RAMWRT              (SW_RAMWRT),
        .SW_INTCXROM            (SW_INTCXROM),
        .SW_ALTZP               (SW_ALTZP),
        .SW_SLOTC3ROM           (SW_SLOTC3ROM),
        .SW_INTC3ROM            (SW_INTC3ROM),
        .SW_BANK_SEL            (SW_BANK_SEL),
        .SW_80COL               (SW_80COL),
        .SW_ALTCHARSET          (SW_ALTCHARSET),
        .SW_TEXT                (SW_TEXT),
        .SW_MIXED               (SW_MIXED),
        .SW_PAGE2               (SW_PAGE2),
        .SW_HIRES               (SW_HIRES),
        .SW_AN0                 (SW_AN0),
        .SW_AN1                 (SW_AN1),
        .SW_AN2                 (SW_AN2),
        .SW_DHIRES              (SW_DHIRES),
        .SW_LCRAM               (SW_LCRAM),
        .SW_LCBNK2              (SW_LCBNK2),
        .SW_LCWRT               (SW_LCWRT),
        .SW_LC_PREWRITE         (SW_LC_PREWRITE),
        .SW_BOOTLDR             (SW_BOOTLDR)
    );

    spi_sdcard_block #(
        .CLOCK_HZ               (CLOCK_HZ)
    ) u_sdcard (
        .clk                    (clk),
        .reset_n                (reset_n),
        .C0XX_N                 (!io_access),
        .cpu_phi                (cpu_bus_accept && cpu_valid),
        .cpu_addr               (cpu_addr),
        .cpu_rw                 (cpu_rw),
        .cpu_wdata              (cpu_wdata),
        .cpu_rdata              (spi_rdata),
        .spi_bus_cs             (spi_bus_cs),
        .sd_card_detect_n       (sd_card_detect_n),
        .m_spi_miso             (m_spi_miso),
        .m_spi_mosi             (m_spi_mosi),
        .m_spi_sclk             (m_spi_sclk),
        .m_spi_cs               (m_spi_cs)
    );

    // Slot 2, offset 0: exactly C0A0..C0A3, in bank zero only.
    uart_block #(
        .ADDRESS_MAP            (4'hA),
        .OFFSET_MAP             (2'h0)
    ) u_uart (
        .clk_i                  (clk),
        .reset_i                (uart_reset_n),
        .addr_i                 (cpu_addr[7:0]),
        .wdata_i                (cpu_wdata),
        .rdata_o                (uart_rdata),
        .cs_i                   (cpu_bus_accept && uart_selected),
        .rw_i                   (cpu_rw),
        .uart_rx_irq_o          (uart_rx_irq_o),
        .uart_tx_irq_o          (uart_tx_irq_o),
        .uart_tx_clock_o        (uart_tx_clock_o),
        .uart_rx_clock_o        (uart_rx_clock_o),
        .uart_rx_pin_i          (uart_rx_pin_i),
        .uart_tx_pin_o          (uart_tx_pin_o)
    );

    // 4 KiB overlay. The MMU folds internal firmware reads onto ADDR[11:0].
    prom #(
        .DATA_WIDTH             (8),
        .DEPTH                  (4096),
        .ADDR_WIDTH             (12),
        .INIT_FILE              (BOOT_ROM_FILE)
    ) u_bootrom (
        .clock                  (clk),
        .rdaddress              (mem_addr[11:0]),
        .rden                   (cpu_ready && cpu_valid && !BOOTLDR_N),
        .q                      (boot_rdata)
    );

    // Read side effects occur once at acceptance. In particular, SPI buffer
    // reads must capture the current byte before its offset auto-increments.
    // UART and boot PROM reads arrive one master clock after acceptance.
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            previous_cpu_phase  <= 1'b0;
            cycle_complete      <= 1'b0;
            uart_read_pending   <= 1'b0;
            boot_read_pending   <= 1'b0;
            cpu_rdata           <= 8'hFF;
            cpu_bus_error       <= 1'b0;
        end else begin
            previous_cpu_phase  <= cpu_phase;
            uart_read_pending   <= cpu_bus_accept && uart_bus_cs;
            boot_read_pending   <= cpu_bus_accept && cpu_valid && !BOOTLDR_N;
            if (cpu_bus_accept) begin
                cycle_complete      <= 1'b0;
                cpu_rdata           <= 8'hFF; // Unimplemented I/O reads return FF.
                if (spi_bus_cs) cpu_rdata <= spi_rdata;
                else if (softsw_bus_cs) cpu_rdata <= softsw_rdata;
            end
            if (uart_read_pending) cpu_rdata <= uart_rdata;
            if (boot_read_pending) cpu_rdata <= boot_rdata;
            if (memory_valid) cpu_rdata <= memory_rdata;
            if (memory_done) cycle_complete <= 1'b1;
            if (cpu_ce && !cycle_complete) cpu_bus_error <= 1'b1;
        end
    end

    apple_vga_memory #(
        .CLOCK_HZ               (CLOCK_HZ),
        .BORDER_RGB             (BORDER_RGB),
        .CHAR_ROM_FILE          (CHAR_ROM_FILE),
        .POWERUP_DELAY_US       (POWERUP_DELAY_US),
        .CAS_LATENCY            (CAS_LATENCY),
        .T_REFI_NS              (T_REFI_NS),
        .CACHE_INDEX_BITS       (CACHE_INDEX_BITS),
        .SPEED_GRADE            (SPEED_GRADE)
    ) u_memory (
        .clk                    (clk),
        .reset_n                (reset_n),
        .SW_TEXT                (SW_TEXT),
        .SW_MIXED               (SW_MIXED),
        .SW_PAGE2               (video_page2),
        .SW_HIRES               (SW_HIRES),
        .SW_ALTCHAR             (SW_ALTCHARSET),
        .SW_80COL               (SW_80COL),
        .dhires_enable          (SW_DHIRES),
        .color_enable           (color_enable),
        .mem_instance           (mem_instance),
        .cpu_clk                (cpu_clk),
        .cpu_rise_ce            (cpu_rise_ce),
        .cpu_fall_ce            (cpu_fall_ce),
        .cpu_ready              (cpu_ready),
        .cpu_addr               (mem_addr),
        .cpu_sdram_n            (cpu_sdram_n),
        .cpu_rw                 (cpu_rw),
        .cpu_m1                 (cpu_m1),
        .cpu_wdata              (cpu_wdata),
        .cpu_rdata              (memory_rdata),
        .cpu_rdata_valid        (memory_valid),
        .cpu_done               (memory_done),
        .phase_ready            (phase_ready),
        .phase_overrun          (phase_overrun),
        .vga_r                  (vga_r),
        .vga_g                  (vga_g),
        .vga_b                  (vga_b),
        .vga_hsync_n            (vga_hsync_n),
        .vga_vsync_n            (vga_vsync_n),
        .vga_de                 (vga_de),
        .vga_pixel_ce           (vga_pixel_ce),
        .v_blanking             (v_blanking),
        .video_underrun         (video_underrun),
        .fetch_error            (fetch_error),
        .SD_data                (SD_data),
        .SD_addr                (SD_addr),
        .SD_dqm                 (SD_dqm),
        .SD_ba                  (SD_ba),
        .SD_cs                  (SD_cs),
        .SD_we                  (SD_we),
        .SD_ras                 (SD_ras),
        .SD_cas                 (SD_cas),
        .SD_ready               (SD_ready),
        .SD_clk                 (SD_clk),
        .SD_cke                 (SD_cke),
        .DEBUG_refresh          (DEBUG_refresh),
        .DEBUG_active           (DEBUG_active)
    );
endmodule
