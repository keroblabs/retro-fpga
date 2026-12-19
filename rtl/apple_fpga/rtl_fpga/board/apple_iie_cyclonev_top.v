// QMTECH 5CEFA5F23 core V02 + daughterboard V05.
// Board layer: clocks, electrical I/O, and daughterboard pin routing.
module apple_iie_cyclonev_top #(
    parameter integer CLOCK_HZ = 50_350_000
) (
    input  wire        CLK_50M,
    input  wire        KEY1_N,
    input  wire        KEY1_RP2040_N,
    input  wire        spi_cs,
    input  wire        spi_clk,
    input  wire        spi_mosi,
    output wire        spi_miso,
    input  wire        CAS_IN,
    output wire        CAS_OUT,
    output wire        SPK_OUT,
    output wire        AN0, AN1, AN2, AN3,
    output wire [4:0]  VGA_R,
    output wire [5:0]  VGA_G,
    output wire [4:0]  VGA_B,
    output wire        VGA_HSYNC_N,
    output wire        VGA_VSYNC_N,
    inout  wire [31:0] SD_data,
    output wire [12:0] SD_addr,
    output wire [3:0]  SD_dqm,
    output wire [1:0]  SD_ba,
    output wire        SD_cs, SD_we, SD_ras, SD_cas, SD_cke, SD_clk,
    output wire        PHY_RESET_N,
    output wire        PHY_MDC, PHY_GTX_CLK, PHY_TXEN, PHY_TXER,
    inout  wire        PHY_MDIO,
    input  wire        PHY_TXCLK, PHY_RXCLK, PHY_RXDV, PHY_RXER,
    output wire [7:0]  PHY_TXD,
    input  wire [3:0]  PHY_RXD,
    input  wire        eth_spi_cs, eth_spi_clk, eth_spi_mosi,
    output wire        eth_spi_miso,
    output wire        SD_CARD_CLK,
    output wire        SD_CARD_CMD,
    output wire        SD_CARD_DAT3,
    input  wire        SD_CARD_DAT0
);
    wire clk, pll_locked;
    wire board_reset_n = KEY1_N & KEY1_RP2040_N;
    // Separate constant string parameters avoid truncating/padding a PLL
    // frequency string in older Quartus Verilog elaborators.
    generate
        if (CLOCK_HZ == 50_350_000) begin : g_slow
            apple_iie_system_pll #(.OUTPUT_FREQ("50.350000 MHz")) u_pll (
                .refclk(CLK_50M), .rst(!board_reset_n), .clk(clk), .locked(pll_locked));
        end else if (CLOCK_HZ == 100_700_000) begin : g_fast
            apple_iie_system_pll #(.OUTPUT_FREQ("100.700000 MHz")) u_pll (
                .refclk(CLK_50M), .rst(!board_reset_n), .clk(clk), .locked(pll_locked));
        end else begin : g_invalid_clock
            // A deliberately undefined entity rejects unsupported builds.
            unsupported_apple_iie_master_clock invalid();
        end
    endgenerate

    // Either reset input asserts both the PLL and Apple resets. Loss of lock
    // also asserts Apple reset even if the master stops; release requires
    // both reset inputs high, PLL lock, and four master clock edges.
    wire async_reset_n = board_reset_n & pll_locked;
    (* altera_attribute = "-name SYNCHRONIZER_IDENTIFICATION FORCED_IF_ASYNCHRONOUS" *)
    reg [3:0] reset_release = 4'b0000;
    always @(posedge clk or negedge async_reset_n) begin
        if (!async_reset_n) reset_release <= 4'b0000;
        else                reset_release <= {reset_release[2:0], 1'b1};
    end
    wire reset_n = reset_release[3];

    // Cassette input is asynchronous and much slower than the master.
    // JP1 pin 3 has an external 4.7 kohm pull-up.
    (* altera_attribute = "-name SYNCHRONIZER_IDENTIFICATION FORCED_IF_ASYNCHRONOUS" *)
    reg [1:0] cas_sync;
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) cas_sync <= 2'b11;
        else          cas_sync <= {cas_sync[0], CAS_IN};
    end

    wire [3:0] rgb_r, rgb_g, rgb_b;
    wire video_de, hsync_n, vsync_n;
    // Bit replication retains the exact internal RGB444 palette and uses
    // all of the daughterboard DAC's RGB565 bits. Blank outside active video.
    assign VGA_R = (reset_n && video_de) ? {rgb_r, rgb_r[3]} : 5'b0;
    assign VGA_G = (reset_n && video_de) ? {rgb_g, rgb_g[3:2]} : 6'b0;
    assign VGA_B = (reset_n && video_de) ? {rgb_b, rgb_b[3]} : 5'b0;
    assign VGA_HSYNC_N = reset_n ? hsync_n : 1'b1;
    assign VGA_VSYNC_N = reset_n ? vsync_n : 1'b1;

    // Independent 10/100 full-duplex MAC; no CPU or SDRAM arbitration.
    assign PHY_GTX_CLK = 1'b0;
    assign PHY_TXER = 1'b0;
    assign PHY_TXD[7:4] = 4'b0;
    eth_controller #(.CLOCK_HZ(CLOCK_HZ)) u_eth (
        .clk(clk), .reset_n(reset_n),
        .spi_cs(eth_spi_cs), .spi_clk(eth_spi_clk),
        .spi_mosi(eth_spi_mosi), .spi_miso(eth_spi_miso),
        .phy_reset_n(PHY_RESET_N), .mdc(PHY_MDC), .mdio(PHY_MDIO),
        .rxclk(PHY_RXCLK), .rxdv(PHY_RXDV), .rxer(PHY_RXER), .rxd(PHY_RXD),
        .txclk(PHY_TXCLK), .txen(PHY_TXEN), .txd(PHY_TXD[3:0])
    );

    wire sdram_controller_clk;
    // Match the verified same-phase SDRAM contract. Do not create a
    // different PLL phase or invert this clock: the controller's capture
    // and SDRAM timing equations depend on rising-edge alignment.
    altddio_out #(
        .intended_device_family("Cyclone V"), .width(1),
        .power_up_high("OFF"), .oe_reg("UNREGISTERED")
    ) u_sd_clock (
        .outclock(sdram_controller_clk), .outclocken(1'b1),
        .datain_h(1'b1), .datain_l(1'b0), .oe(1'b1),
        .aclr(1'b0), .aset(1'b0), .dataout(SD_clk)
    );

    apple_fpga_cpu_top #(
        .CLOCK_HZ(CLOCK_HZ),
        .CAS_LATENCY(2), .T_REFI_NS(7812), .SPEED_GRADE(6),
        .BOOT_ROM_FILE("../../../rtl/apple_fpga/rtl_fpga/apple_system/boot_rom.hex"),
        .CHAR_ROM_FILE("../../../rtl/apple_fpga/rtl_fpga/apple_vga/charmap.hex")
    ) u_apple (
        .clk(clk), .reset_n(reset_n),
        // Active-low interrupts kept deasserted until the RP2040 ABI exists.
        .irq_n(1'b1), .nmi_n(1'b1), .abort_n(1'b1),
        .spi_cs(spi_cs), .spi_clk(spi_clk), .spi_mosi(spi_mosi), .spi_miso(spi_miso),
        // J9 has no routed card-detect contact. A card that does not
        // answer will be handled by the SD engine/driver timeouts.
        .sd_card_detect_n(1'b0), .sd_spi_miso(SD_CARD_DAT0),
        .sd_spi_mosi(SD_CARD_CMD), .sd_spi_sclk(SD_CARD_CLK), .sd_spi_cs_n(SD_CARD_DAT3),
        .CAS_IN(cas_sync[1]), .CAS_OUT(CAS_OUT), .SPK_OUT(SPK_OUT),
        .AN0(AN0), .AN1(AN1), .AN2(AN2), .AN3(AN3),
        .vga_r(rgb_r), .vga_g(rgb_g), .vga_b(rgb_b),
        .vga_hsync_n(hsync_n), .vga_vsync_n(vsync_n), .vga_de(video_de),
        .SD_data(SD_data), .SD_addr(SD_addr), .SD_dqm(SD_dqm),
        .SD_ba(SD_ba), .SD_cs(SD_cs), .SD_we(SD_we), .SD_ras(SD_ras),
        .SD_cas(SD_cas), .SD_cke(SD_cke), .SD_clk(sdram_controller_clk)
        // Core observation ports intentionally left internal/unconnected.
        // Debug routing and LED ownership are a subsequent step.
    );
endmodule

// Quartus-native Altera PLL IP megafunction. Fractional-N is necessary
// for the nominal 50.35/100.7 MHz profiles from a 50 MHz reference.
// The fitter must confirm the achieved frequency and actual PLL settings.
module apple_iie_system_pll #(
    parameter OUTPUT_FREQ = "50.350000 MHz"
) (
    input wire refclk, rst,
    output wire clk, locked
);
    wire [0:0] outclk;
    altera_pll #(
        .fractional_vco_multiplier("true"),
        .reference_clock_frequency("50.000000 MHz"),
        .operation_mode("normal"),
        .number_of_clocks(1),
        .output_clock_frequency0(OUTPUT_FREQ),
        .phase_shift0("0 ps"), .duty_cycle0(50),
        .pll_type("General"), .pll_subtype("General")
    ) u_ip (
        .refclk(refclk), .rst(rst), .fbclk(1'b0),
        .outclk(outclk), .locked(locked), .fboutclk()
    );
    assign clk = outclk[0];
endmodule
