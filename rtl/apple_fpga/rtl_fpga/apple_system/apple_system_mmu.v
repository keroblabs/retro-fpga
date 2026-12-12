// Derived from rtl_single/mmu_addr.v, mmu_addr16.v, memory_select.v
// and slot_control.v. Logical addresses before the SDRAM bridge shuffle.
module apple_system_mmu (
    input wire clk, reset_n, cpu_fall_ce,
    input wire [15:0] address,
    input wire rw,
    input wire [3:0] C073_BANK_DATA,
    input wire boot_active,
    input wire EXP16_BANK, EXP16_RAM, EXP16_WRITE,
    input wire SW_RAMRD, SW_RAMWR, SW_80STORE, SW_HIRES, SW_PAGE2, SW_ALTZP,
    input wire SW_SLOTXROM, SW_SLOT3ROM,
    output wire [23:0] cpu_addr,
    output wire cpu_sdram_n,
    output wire C0XX_N
);
    wire D_FXXX_INT,DXXX_INT,IOSTB_INT,IOSEL_INT,CFFF_INT,C0XX_INT;
    wire M_0XXX_BXXX_INT,M_00_01XX_INT,M_04_07FF_INT,M_2_3FFF_INT;
    apple_system_memory_map u_map (
        .ADDR(address), .D_FXXX_INT(D_FXXX_INT), .DXXX_INT(DXXX_INT),
        .IOSTB_INT(IOSTB_INT), .IOSEL_INT(IOSEL_INT), .CFFF_INT(CFFF_INT),
        .C0XX_INT(C0XX_INT), .M_0XXX_BXXX_INT(M_0XXX_BXXX_INT),
        .M_00_01XX_INT(M_00_01XX_INT), .M_04_07FF_INT(M_04_07FF_INT),
        .M_2_3FFF_INT(M_2_3FFF_INT)
    );

    reg [3:0] aux_bank;
    reg [2:0] slot_latch;
    wire [2:0] slot_index = IOSEL_INT ? address[10:8] : slot_latch;
    wire internal_cxrom = SW_SLOTXROM | (~SW_SLOT3ROM & (slot_index==3'd3));
    wire exp16_ram_en = rw ? EXP16_RAM : EXP16_WRITE;
    wire aux_rd_wr = rw ? SW_RAMRD : SW_RAMWR;
    // Former mmu_addr16 truth table; combinational before bridge capture.
    wire aux_selected = M_0XXX_BXXX_INT ?
        (M_00_01XX_INT ? SW_ALTZP :
         ((M_04_07FF_INT & SW_80STORE) |
          (M_2_3FFF_INT & SW_80STORE & SW_HIRES)) ? SW_PAGE2 : aux_rd_wr) :
        (D_FXXX_INT & exp16_ram_en & SW_ALTZP);
    wire ram_enabled = M_0XXX_BXXX_INT | (D_FXXX_INT & exp16_ram_en);
    wire rom_enabled = rw & (((IOSEL_INT | IOSTB_INT) & internal_cxrom) |
                             (D_FXXX_INT & ~exp16_ram_en));
    wire slot_rom = rw & ~internal_cxrom &
                    (IOSEL_INT | (IOSTB_INT & (slot_index!=3'd0)));
    wire rom_read = rom_enabled | slot_rom;
    // Bank 16 (AUX15) is the sole Apple/slot ROM backing bank.
    // C073=15 aliases AUX0 after boot, including a selector left at 15
    // when C046 is written. All other AUX banks are always ordinary RAM.
    localparam [4:0] ROM_BANK = 5'd16;
    wire [3:0] effective_aux = (!boot_active && aux_bank==4'd15) ?
                               4'd0 : aux_bank;
    wire [4:0] ram_bank = aux_selected ?
                         ({1'b0,effective_aux}+5'd1) : 5'd0;
    wire [4:0] bank = rom_read ? ROM_BANK : ram_bank;
    wire [15:0] ram_offset = {address[15:13],
                  (DXXX_INT & exp16_ram_en) ? EXP16_BANK : address[12],address[11:0]};
    wire [15:0] slot_offset = IOSEL_INT ?
                    {1'b0,slot_index,4'b0,address[7:0]} :
                    {1'b0,slot_index,address[11:0]};
    assign cpu_addr = {3'b000,bank,rom_read ?
                       (rom_enabled ? address : slot_offset) : ram_offset};
    // Independent final write guard: normal CPU writes can never reach
    // the reserved ROM bank after bootstrap, even if mapping changes.
    wire rom_write_denied = !rw && !boot_active && bank==ROM_BANK;
    assign cpu_sdram_n = ~(reset_n & (ram_enabled | rom_read) & ~rom_write_denied);
    assign C0XX_N = ~C0XX_INT;

    always @(posedge clk) begin
        if (!reset_n) begin
            aux_bank <= 4'd0;
            slot_latch <= 3'd0;
        end else if (cpu_fall_ce) begin
            if (C0XX_INT && address[7:0]==8'h73 && !rw)
                aux_bank <= C073_BANK_DATA;
            if (IOSEL_INT) slot_latch <= address[10:8];
            else if (CFFF_INT) slot_latch <= 3'd0;
        end
    end
endmodule
