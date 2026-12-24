// Derived from rtl_single/io_common.v. Replace TTL-derived clocks
// with one FPGA master clock and an explicit end-of-CPU-cycle enable.
module apple_system_io (
    input wire clk, reset_n, cpu_fall_ce, rw, C0XX_N,
    input wire [7:0] address,
    input wire KBD_AKD_IN, VIDEO_VLB, CAS_IN, SW0, SW1, SW2,
    input wire PDL0,PDL1,PDL2,PDL3,
    output wire DHIRES_state_n, PDL_STROBE_n, KBDSEL_n,
    output wire C01X_N,C010_N,C06X_N,IOMEM_N,D7_c01x,D7_c06x,
    output reg CAS_OUT,SPK_OUT,
    output wire EXP16_BANK,EXP16_RAM,EXP16_WRITE,
    output wire SW_RAMRD,SW_RAMWR,SW_SLOTXROM,SW_SLOT3ROM,
    output wire SW_ALTZP,SW_80STORE,SW_PAGE2,SW_HIRES,
    output wire SW_TEXT,SW_MIXED,SW_80COL,SW_ALTCHAR,
    output wire AN0,AN1,AN2,AN3,
    output reg [1:0] rgb_mode
);
    wire c0 = !C0XX_N;
    wire c00 = c0 && address[7:4]==4'h0;
    wire c01 = c0 && address[7:4]==4'h1;
    wire c05 = c0 && address[7:4]==4'h5;
    wire c06 = c0 && address[7:4]==4'h6;
    wire c08 = c0 && address[7:4]==4'h8;
    reg [7:0] c00_switches,c05_switches;
    assign {SW_ALTCHAR,SW_80COL,SW_SLOT3ROM,SW_ALTZP,
            SW_SLOTXROM,SW_RAMWR,SW_RAMRD,SW_80STORE}=c00_switches;
    assign {AN3,AN2,AN1,AN0,SW_HIRES,SW_PAGE2,SW_MIXED,SW_TEXT}=c05_switches;
    assign KBDSEL_n=~(reset_n & c00 & rw);
    assign C01X_N=~(reset_n & c01);
    assign C010_N=~(reset_n & c01 & (address[3:0]==4'h0));
    assign C06X_N=~(reset_n & c06 & rw);
    // Only the canonical mailbox ports. The old +4/+8/+12 mirrors
    // overlap the SD controller in the rest of this I/O window.
    assign IOMEM_N=~(reset_n & c0 & (address>=8'hf1) & (address<=8'hf3));
    assign DHIRES_state_n=~(reset_n & c0 & (address==8'h7f));
    assign PDL_STROBE_n=~(reset_n & c0 &
                         ((address==8'h70) | ((address==8'h73) & ~rw)));
    wire [15:0] status={SW_80COL,SW_ALTCHAR,SW_HIRES,SW_PAGE2,
                       SW_MIXED,SW_TEXT,VIDEO_VLB,SW_80STORE,
                       SW_SLOT3ROM,SW_ALTZP,SW_SLOTXROM,SW_RAMWR,
                       SW_RAMRD,EXP16_RAM,EXP16_BANK,KBD_AKD_IN};
    wire [7:0] inputs={PDL3,PDL2,PDL1,PDL0,SW2,SW1,SW0,CAS_IN};
    assign D7_c01x=c01 ? status[address[3:0]] : 1'b0;
    assign D7_c06x=c06 ? inputs[address[2:0]] : 1'b0;
    always @(posedge clk) begin
        if (!reset_n) begin
            c00_switches <= 8'd0;
            c05_switches <= 8'd0;
            rgb_mode     <= 2'b11;
            CAS_OUT <= 1'b0;
            SPK_OUT <= 1'b0;
        end else if (cpu_fall_ce) begin
            if (c00 && !rw) c00_switches[address[3:1]] <= address[0];
            if (c05) begin
                c05_switches[address[3:1]] <= address[0];
                // AppleColor RGB / Video-7 2-bit mode shift register:
                // rising edge of AN3 ($C05E -> $C05F) shifts in SW_80COL.
                if (address[3:0] == 4'hf && !AN3)
                    rgb_mode <= {rgb_mode[0], SW_80COL};
            end
            if (c0 && address[7:4]==4'h2) CAS_OUT <= ~CAS_OUT;
            if (c0 && address[7:4]==4'h3) SPK_OUT <= ~SPK_OUT;
        end
    end
    apple_system_mem_exp16 u_lc (
        .C08X(~c08), .clk(clk), .cpu_fall_ce(cpu_fall_ce),
        .RESET(reset_n), .ADDR(address[3:0]), .EXP16_BANK(EXP16_BANK),
        .EXP16_RAM(EXP16_RAM), .EXP16_WRITE(EXP16_WRITE)
    );
endmodule
