// -----------------------------------------------------------------------------
// softswitch — Apple IIe soft switches plus bootloader and aux-bank controls
//
// Independent Apple IIe core under verilog/softswitch/.
//
// Interface:
//   cpu_addr     $C0xx low byte; mem_dev_io qualifies the full I/O page.
//   cpu_din      CPU write data; $C073 latches bits 6:0 and ignores bit 7.
//   cpu_rw       1 = read, 0 = write.
//   cpu_phi      one system-clock-wide enable per completed CPU bus access.
//   cpu_dout     bit-7 status or zero-extended seven-bit BANK_SEL readback.
//   softsw_bus_cs 1 only for status/register reads driven by this block.
//
// Address ownership:
//   $C000-$C00F  WRITE-only IIe memory/video strobes. $C000 read is KBD.
//   $C011-$C01F  READ-only status; $C010 belongs to keyboard/KBDSTRB.
//   $C020-$C02F  READ/WRITE cassette output toggle.
//   $C030-$C03F  READ/WRITE speaker output toggle.
//   $C04E-$C04F  READ/WRITE bootloader control; A0=0 disables, A0=1 enables.
//   $C050-$C05F  READ/WRITE video mode, AN0-AN2 and DHIRES strobes.
//   $C060-$C067  READ-only cassette/button/paddle GPIO in bit 7; +8 mirrors.
//   $C073        READ/WRITE seven-bit auxiliary bank selector; reset = 0.
//   $C080-$C08F  READ/WRITE Language Card selection and write arming.
//
// Not owned here: keyboard, paddle timing/trigger, disk, slot I/O and
// expansion ROM selection; those require separate blocks. $C070-$C07F,
// except $C073, belongs to the paddle controller and floating bus.
// No IIgs NEWVIDEO, TBCOLOR, SHADOW, CYAREG, STATEREG or ROMWRT.
// SW_BOOTLDR is a project extension, enabled on reset.
//
// SW_SLOTC3ROM is 1 when the *external* slot-3 ROM is selected, matching
// $C017 status. SW_INTC3ROM is its complement, for a memory mux that wants
// 1 = internal C3 ROM. INTCXROM takes precedence over this selector.
//
// Store the inverted AN3 selection directly as active-high DHIRES:
// $C05E enables it and $C05F disables it, on either read or write.
// ----------------------------------------------------------------------------- 
module softswitch (
    input  wire       clk,
    input  wire       reset_n,

    input  wire [7:0] cpu_addr,
    input  wire [7:0] cpu_din,
    output reg  [7:0] cpu_dout,
    input  wire       cpu_rw,
    input  wire       cpu_phi,
    input  wire       mem_dev_io, // Active-high page qualification: !C0XX_N.
    input  wire       v_blanking, // 1 = vertical blanking; horizontal blanking must not affect it.

    output wire       softsw_bus_cs,

    // Cassette, speaker and game-port GPIO. Inputs read directly in bit 7.
    output reg        cas_sig_out,
    output reg        speaker_out,
    input  wire       cas_sig_in,
    input  wire       button_0_in,
    input  wire       button_1_in,
    input  wire       button_2_in,
    input  wire       paddle_0_in,
    input  wire       paddle_1_in,
    input  wire       paddle_2_in,
    input  wire       paddle_3_in,

    // Apple IIe memory selection
    output wire       SW_80STORE,
    output wire       SW_RAMRD,
    output wire       SW_RAMWRT,
    output wire       SW_INTCXROM,
    output wire       SW_ALTZP,
    output wire       SW_SLOTC3ROM,
    output wire       SW_INTC3ROM,
    output wire [6:0] SW_BANK_SEL,

    // Apple IIe video and annunciators
    output wire       SW_80COL,
    output wire       SW_ALTCHARSET,
    output wire       SW_TEXT,
    output wire       SW_MIXED,
    output wire       SW_PAGE2,
    output wire       SW_HIRES,
    output wire       SW_AN0,
    output wire       SW_AN1,
    output wire       SW_AN2,
    output wire       SW_DHIRES,

    // Apple IIe built-in Language Card
    output wire       SW_LCRAM,
    output wire       SW_LCBNK2,
    output wire       SW_LCWRT,
    output wire       SW_LC_PREWRITE,

    // Project bootloader overlay ($C04E off / $C04F on)
    output wire       SW_BOOTLDR
);

// State registers. Values are raw soft-switch states, not effective video
// modes or bank addresses; the memory and video blocks combine them.
reg ss_80store;
reg ss_ramrd;
reg ss_ramwrt;
reg ss_intcxrom;
reg ss_altzp;
reg ss_slotc3rom;
reg [6:0] ss_bank_sel;
reg ss_80col;
reg ss_altcharset;

reg ss_text;
reg ss_mixed;
reg ss_page2;
reg ss_hires;
reg ss_an0;
reg ss_an1;
reg ss_an2;
reg ss_dhires;

reg ss_lcram;
reg ss_lcbnk2;
reg ss_lcwrt;
reg ss_lc_prewrite;
reg ss_bootldr;

assign SW_80STORE    = ss_80store;
assign SW_RAMRD      = ss_ramrd;
assign SW_RAMWRT     = ss_ramwrt;
assign SW_INTCXROM   = ss_intcxrom;
assign SW_ALTZP      = ss_altzp;
assign SW_SLOTC3ROM  = ss_slotc3rom;
assign SW_INTC3ROM   = ~ss_slotc3rom;
assign SW_BANK_SEL   = ss_bank_sel;

assign SW_80COL      = ss_80col;
assign SW_ALTCHARSET = ss_altcharset;
assign SW_TEXT       = ss_text;
assign SW_MIXED      = ss_mixed;
assign SW_PAGE2      = ss_page2;
assign SW_HIRES      = ss_hires;
assign SW_AN0        = ss_an0;
assign SW_AN1        = ss_an1;
assign SW_AN2        = ss_an2;
assign SW_DHIRES     = ss_dhires;

assign SW_LCRAM      = ss_lcram;
assign SW_LCBNK2     = ss_lcbnk2;
assign SW_LCWRT      = ss_lcwrt;
assign SW_LC_PREWRITE = ss_lc_prewrite;
assign SW_BOOTLDR    = ss_bootldr;

wire addr_aux_write = mem_dev_io && !cpu_rw &&
                      (cpu_addr[7:4] == 4'h0);
wire addr_status_read = mem_dev_io && cpu_rw &&
                        (cpu_addr[7:4] == 4'h1) &&
                        (cpu_addr[3:0] != 4'h0);
wire addr_cassette = mem_dev_io && (cpu_addr[7:4] == 4'h2);
wire addr_speaker = mem_dev_io && (cpu_addr[7:4] == 4'h3);
wire addr_gpio_read = mem_dev_io && cpu_rw && (cpu_addr[7:4] == 4'h6);
wire addr_video = mem_dev_io && (cpu_addr[7:4] == 4'h5);
wire addr_lc = mem_dev_io && (cpu_addr[7:4] == 4'h8);
wire addr_bootldr = mem_dev_io && (cpu_addr[7:1] == 7'h27);
wire addr_bank_sel = mem_dev_io && (cpu_addr == 8'h73);
wire unused_cpu_din = cpu_din[7]; // Only seven selector bits are implemented.

// Only take ownership of reads with meaningful return data. In particular,
// C000 KBD, C010 KBDSTRB, C07x except C073, audio/boot/video strobes and LC
// accesses do NOT drive a fabricated zero into the CPU read bus; their read
// value is peripheral / floating-bus behaviour, supplied by the machine.
assign softsw_bus_cs = addr_status_read || addr_gpio_read ||
                       (addr_bank_sel && cpu_rw);

always @(*) begin
    cpu_dout = 8'h00;
    if (addr_bank_sel && cpu_rw) begin
        cpu_dout = {1'b0, ss_bank_sel};
    end else if (addr_gpio_read) begin
        // A3 is a mirror; A2:A0 select one of eight external GPIO signals.
        case (cpu_addr[2:0])
            3'h0: cpu_dout = {cas_sig_in,  7'b0};
            3'h1: cpu_dout = {button_0_in, 7'b0};
            3'h2: cpu_dout = {button_1_in, 7'b0};
            3'h3: cpu_dout = {button_2_in, 7'b0};
            3'h4: cpu_dout = {paddle_0_in, 7'b0};
            3'h5: cpu_dout = {paddle_1_in, 7'b0};
            3'h6: cpu_dout = {paddle_2_in, 7'b0};
            3'h7: cpu_dout = {paddle_3_in, 7'b0};
        endcase
    end else if (addr_status_read) begin
        case (cpu_addr)
            8'h11: cpu_dout = {ss_lcbnk2,     7'b0};
            8'h12: cpu_dout = {ss_lcram,      7'b0};
            8'h13: cpu_dout = {ss_ramrd,      7'b0};
            8'h14: cpu_dout = {ss_ramwrt,     7'b0};
            8'h15: cpu_dout = {ss_intcxrom,   7'b0};
            8'h16: cpu_dout = {ss_altzp,      7'b0};
            8'h17: cpu_dout = {ss_slotc3rom,  7'b0};
            8'h18: cpu_dout = {ss_80store,    7'b0};
            // RDVBLBAR: 1 during active display, 0 in vertical blanking.
            8'h19: cpu_dout = {~v_blanking,   7'b0};
            8'h1a: cpu_dout = {ss_text,       7'b0};
            8'h1b: cpu_dout = {ss_mixed,      7'b0};
            8'h1c: cpu_dout = {ss_page2,      7'b0};
            8'h1d: cpu_dout = {ss_hires,      7'b0};
            8'h1e: cpu_dout = {ss_altcharset, 7'b0};
            8'h1f: cpu_dout = {ss_80col,      7'b0};
            default: cpu_dout = 8'h00;
        endcase
    end
end

always @(posedge clk or negedge reset_n) begin
    if (!reset_n) begin
        cas_sig_out   <= 1'b0;
        speaker_out   <= 1'b0;
        ss_80store    <= 1'b0;
        ss_ramrd      <= 1'b0;
        ss_ramwrt     <= 1'b0;
        ss_intcxrom   <= 1'b0;
        ss_altzp      <= 1'b0;
        ss_slotc3rom  <= 1'b0; // internal C3 ROM selected initially
        ss_bank_sel   <= 7'h00; // native auxiliary bank
        ss_80col      <= 1'b0;
        ss_altcharset <= 1'b0;

        ss_text       <= 1'b1; // power up displaying text
        ss_mixed      <= 1'b0;
        ss_page2      <= 1'b0;
        ss_hires      <= 1'b0;
        ss_an0        <= 1'b1; // inactive (high) annunciator outputs
        ss_an1        <= 1'b1;
        ss_an2        <= 1'b1;
        ss_dhires     <= 1'b0;

        ss_lcram       <= 1'b0; // ROM visible on read
        ss_lcbnk2      <= 1'b1;
        ss_lcwrt       <= 1'b1; // IIe reset: ROM reads, RAM writes enabled
        ss_lc_prewrite <= 1'b0;
        ss_bootldr     <= 1'b1;
    end else if (cpu_phi) begin
        // All $C02x/$C03x aliases toggle once on either read or write.
        if (addr_cassette) cas_sig_out <= ~cas_sig_out;
        if (addr_speaker) speaker_out <= ~speaker_out;

        // $C04E/$C04F: A0 sets the overlay state on either read or write.
        if (addr_bootldr) ss_bootldr <= cpu_addr[0];

        // $C073: data-driven bank selector, independent of video/LC state.
        if (addr_bank_sel && !cpu_rw) ss_bank_sel <= cpu_din[6:0];

        // $C000-$C00F: Apple IIe WRITE-only strobes, never read strobes.
        if (addr_aux_write) begin
            case (cpu_addr[3:0])
                4'h0: ss_80store    <= 1'b0;
                4'h1: ss_80store    <= 1'b1;
                4'h2: ss_ramrd      <= 1'b0;
                4'h3: ss_ramrd      <= 1'b1;
                4'h4: ss_ramwrt     <= 1'b0;
                4'h5: ss_ramwrt     <= 1'b1;
                4'h6: ss_intcxrom   <= 1'b0;
                4'h7: ss_intcxrom   <= 1'b1;
                4'h8: ss_altzp      <= 1'b0;
                4'h9: ss_altzp      <= 1'b1;
                4'ha: ss_slotc3rom  <= 1'b0; // internal ROM (SLOTC3ROMOFF)
                4'hb: ss_slotc3rom  <= 1'b1; // external ROM (SLOTC3ROMON)
                4'hc: ss_80col      <= 1'b0;
                4'hd: ss_80col      <= 1'b1;
                4'he: ss_altcharset <= 1'b0;
                4'hf: ss_altcharset <= 1'b1;
            endcase
        end

        // $C050-$C057: mode strobes on either CPU read or write.
        // $C058-$C05D: AN0-AN2; $C05E/$C05F: active-high DHIRES.
        if (addr_video) begin
            case (cpu_addr[3:0])
                4'h0: ss_text  <= 1'b0;
                4'h1: ss_text  <= 1'b1;
                4'h2: ss_mixed <= 1'b0;
                4'h3: ss_mixed <= 1'b1;
                4'h4: ss_page2 <= 1'b0;
                4'h5: ss_page2 <= 1'b1;
                4'h6: ss_hires <= 1'b0;
                4'h7: ss_hires <= 1'b1;
                4'h8: ss_an0    <= 1'b0;
                4'h9: ss_an0    <= 1'b1;
                4'ha: ss_an1    <= 1'b0;
                4'hb: ss_an1    <= 1'b1;
                4'hc: ss_an2    <= 1'b0;
                4'hd: ss_an2    <= 1'b1;
                4'he: ss_dhires <= 1'b1;
                4'hf: ss_dhires <= 1'b0;
            endcase
        end

        // Language Card: C080-C08F; bit 3 is bank (0=2, 1=1);
        // bit 2 is an address mirror; bits 1:0 select read/write mode.
        // Any two odd LC reads enable writes, including different banks and
        // mirrors. Ordinary memory accesses leave prewrite unchanged. Odd LC
        // writes clear prewrite but preserve an already enabled write latch.
        if (addr_lc) begin
            ss_lcbnk2 <= ~cpu_addr[3];
            ss_lcram  <= (cpu_addr[1:0] == 2'b00) ||
                         (cpu_addr[1:0] == 2'b11);

            if (cpu_addr[0]) begin
                if (cpu_rw && ss_lc_prewrite) ss_lcwrt <= 1'b1;
                ss_lc_prewrite <= cpu_rw;
            end else begin
                // Even-address access always write-protects and disarms.
                ss_lcwrt       <= 1'b0;
                ss_lc_prewrite <= 1'b0;
            end
        end
    end
end

endmodule
