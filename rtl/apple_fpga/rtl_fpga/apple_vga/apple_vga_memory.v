module apple_vga_memory #(
    parameter integer   CLOCK_HZ         = 100_700_000,
    parameter [11:0]    BORDER_RGB       = 12'h000,
    parameter           CHAR_ROM_FILE    = "../../rtl_fpga/apple_vga/charmap.hex",
    parameter integer   POWERUP_DELAY_US = 655,
    parameter integer   CAS_LATENCY      = 2,
    parameter integer   T_REFI_NS        = 7812,
    parameter integer   CACHE_INDEX_BITS = 8,
    parameter integer   SPEED_GRADE      = 6
) (
    input wire          clk,
    input wire          reset_n,

    input wire          SW_TEXT,
    input wire          SW_MIXED,
    input wire          SW_PAGE2,
    input wire          SW_HIRES,
    input wire          SW_ALTCHAR,
    input wire          SW_80COL,
    input wire          dhires_enable,
    input wire          color_enable,

    output wire         cpu_clk,
    output wire         cpu_rise_ce,
    output wire         cpu_fall_ce,
    output wire         cpu_ready,
    input wire [23:0]   cpu_addr,
    input wire          cpu_sdram_n,
    input wire          cpu_rw,
    input wire          cpu_m1,
    input wire [7:0]    cpu_wdata,
    output wire [7:0]   cpu_rdata,
    output wire         cpu_rdata_valid,
    output wire         cpu_done,

    output wire         phase_ready,
    output wire         phase_overrun,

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
    output wire         DEBUG_active
);
    reg [3:0]           flash_frames;
    reg                 flash_clk,
                        flash_vsync_n;
    reg                 phase_enabled;
    wire                mmu_phase = phase_enabled && cpu_clk;
    wire                fetch_req,
                        raw_video_valid,
                        rendered_video_valid,
                        mmu_video_valid;
    wire [7:0]          fetch_apple_line;
    wire [4:0]          fetch_word;
    wire [2:0]          video_char_line;
    wire [23:0]         translated_address,
                        mmu_video_address;
    wire [31:0]         raw_video_data,
                        rendered_video_data,
                        mmu_video_data;
    wire                rendered_dhires_enable,
                        rendered_color_enable;
    // Only the fetch FSM samples the live controls. Everything downstream
    // uses its snapshot, including glyph flashing and effective MIXED mode.
    wire [8:0]          live_controls = {flash_clk, SW_ALTCHAR, SW_80COL,
                            SW_PAGE2, SW_MIXED, SW_HIRES, SW_TEXT,
                            dhires_enable, color_enable};
    wire [8:0]          fetch_controls;
    wire                line_flash, line_altchar, line_80col, line_page2,
                        line_mixed, line_hires, line_text, line_dhires, line_color;
    assign {line_flash, line_altchar, line_80col, line_page2, line_mixed,
            line_hires, line_text, line_dhires, line_color} = fetch_controls;
    wire                mixed_text = line_mixed && (fetch_apple_line >= 8'd160);
    wire                fetch_hires = line_hires && !mixed_text;
    wire                fetch_text = line_text || mixed_text;
    wire                fetch_lores = !fetch_text && !fetch_hires;
    wire                translated_dhires_enable = fetch_text ? line_80col : line_dhires;
    wire                translated_color_enable = (fetch_text && !fetch_hires) ?
                                                    1'b0 : line_color;

    assign cpu_ready = reset_n && phase_enabled;

    // Divide the ~60 Hz raster by 30: 15 frames per half-cycle (~2 Hz).
    // VSYNC is already synchronous to clk; flash_clk is sampled glyph state.
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            flash_frames  <= 4'd0;
            flash_clk     <= 1'b0;
            flash_vsync_n <= 1'b1;
        end else begin
            flash_vsync_n <= vga_vsync_n;
            if (flash_vsync_n && !vga_vsync_n) begin
                if (flash_frames == 4'd14) begin
                    flash_frames <= 4'd0;
                    flash_clk    <= ~flash_clk;
                end else begin
                    flash_frames <= flash_frames + 4'd1;
                end
            end
        end
    end

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) phase_enabled <= 1'b0;
        else if (SD_ready && phase_ready && cpu_rise_ce) phase_enabled <= 1'b1;
    end

    apple_vga #(
        .CLOCK_HZ       (CLOCK_HZ),
        .BORDER_RGB     (BORDER_RGB)
    ) u_vga (
        .clk                (clk),
        .reset_n            (reset_n),
        .cpu_clk            (cpu_clk),
        .cpu_rise_ce        (cpu_rise_ce),
        .cpu_fall_ce        (cpu_fall_ce),
        .fetch_req          (fetch_req),
        .fetch_apple_line   (fetch_apple_line),
        .fetch_word         (fetch_word),
        .video_data         (rendered_video_data),
        .video_data_valid   (rendered_video_valid),
        .dhires_enable      (rendered_dhires_enable),
        .color_enable       (rendered_color_enable),
        .live_controls      (live_controls),
        .fetch_controls     (fetch_controls),
        .fetch_lores        (fetch_lores),
        .vga_r              (vga_r),
        .vga_g              (vga_g),
        .vga_b              (vga_b),
        .vga_hsync_n        (vga_hsync_n),
        .vga_vsync_n        (vga_vsync_n),
        .vga_de             (vga_de),
        .vga_pixel_ce       (vga_pixel_ce),
        .v_blanking         (v_blanking),
        .video_underrun     (video_underrun),
        .fetch_error        (fetch_error)
    );

    video_addr_gen u_address (
        .fetch_apple_line   (fetch_apple_line),
        .fetch_word         (fetch_word),
        .SW_PAGE2           (line_page2),
        .SW_HIRES_eff       (fetch_hires),
        .SW_TEXT_eff        (fetch_text && !fetch_hires),
        .video_logical_addr (translated_address),
        .video_char_line    (video_char_line)
    );

    apple_vga_mmu_adapter u_adapter (
        .clk                    (clk),
        .reset_n                (reset_n),
        .cpu_phase              (mmu_phase),
        .mmu_ready              (SD_ready),
        .mmu_cpu_done           (cpu_done),
        .fetch_req              (fetch_req),
        .translated_video_addr  (translated_address),
        .translated_dhires_enable (translated_dhires_enable),
        .translated_color_enable  (translated_color_enable),
        .mmu_video_addr         (mmu_video_address),
        .mmu_video_rdata        (mmu_video_data),
        .mmu_video_rdata_valid  (mmu_video_valid),
        .video_data             (raw_video_data),
        .video_data_valid       (raw_video_valid),
        .dhires_enable          (rendered_dhires_enable),
        .color_enable           (rendered_color_enable)
    );

    video_data #(
        .CHAR_ROM_FILE          (CHAR_ROM_FILE)
    ) u_text (
        .clk                    (clk),
        .reset_n                (reset_n),
        .flash_clk              (line_flash),
        .SW_HIRES               (fetch_hires),
        .SW_TEXT                (fetch_text),
        .SW_ALTCHAR             (line_altchar),
        .fetch_req              (fetch_req),
        .video_char_line        (video_char_line),
        .video_data_in          (raw_video_data),
        .video_data_valid_in    (raw_video_valid),
        .video_data_out         (rendered_video_data),
        .video_data_valid_out   (rendered_video_valid)
    );

    sdram_mmu_bridge #(
        .CLOCK_HZ               (CLOCK_HZ),
        .POWERUP_DELAY_US       (POWERUP_DELAY_US),
        .CAS_LATENCY            (CAS_LATENCY),
        .SPEED_GRADE            (SPEED_GRADE),
        .T_REFI_NS              (T_REFI_NS),
        .CACHE_INDEX_BITS       (CACHE_INDEX_BITS)
    ) u_mmu (
        .clk                    (clk),
        .reset_n                (reset_n),
        .cpu_phase              (mmu_phase),
        .cpu_addr               (cpu_addr),
        .cpu_sdram_n            (cpu_sdram_n),
        .cpu_rw                 (cpu_rw),
        .cpu_m1                 (cpu_m1),
        .cpu_wdata              (cpu_wdata),
        .cpu_rdata              (cpu_rdata),
        .cpu_rdata_valid        (cpu_rdata_valid),
        .cpu_done               (cpu_done),
        .video_addr             (mmu_video_address),
        .video_rdata            (mmu_video_data),
        .video_rdata_valid      (mmu_video_valid),
        .phase_ready            (phase_ready),
        .phase_overrun          (phase_overrun),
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
