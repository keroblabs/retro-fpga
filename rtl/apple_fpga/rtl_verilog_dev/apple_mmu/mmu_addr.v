module mmu_addr(
    input [23:0]    ADDR,

    input           EXP16_BANK, // SW_LCBNK2: 1 = D000 backing, 0 = C000 backing
    input           EXP16_WRITE, // SW_LCWRT: 1 = D000 write, 0 = C000 write
    input           EXP16_RAM, // SW_LCRAM: 1 = D000 RAM, 0 = C000 ROM

    input           SW_RAMRD,
    input           SW_RAMWR,
    input           SW_80STORE,
    input           SW_HIRES,
    input           SW_PAGE2,
    input           SW_ALTZP,

    input           SW_SLOTXROM, // SW_INTCXROM: 1 = internal firmware
    input           SW_SLOT3ROM, // SW_SLOTC3ROM: 1 = external slot 3
    input [6:0]     SW_BANK_SEL,
    input           SW_BOOTLDR,

    input           CLK,
    input           PHI_0, // One CLK-wide CPU access enable, not a generated clock.
    input           RESET,

    input           CPU_RW,

    output          RAM_EN_N,
    output          ROM_EN_N,
    output          IOSEL_N,
    output          IOSTB_N,
    output          C0XX_N,
    output          BOOTLDR_N,
    output          SDRAM_N,

    output [23:0]   MEM_ADDR_OUT
);

localparam FW_ROM_PAGE      = 8'hFF;
localparam FW_SLOT_PAGE     = 8'hE3;

wire bank_zero = (ADDR[23:16] == 8'h00);
wire addr_12;
wire addr_16;
wire D_FXXX_INT;
wire DXXX_INT;
wire M_0XXX_BXXX_INT;
wire M_00_01XX_INT;
wire M_04_07FF_INT;  
wire M_2_3FFF_INT;  

wire IOSTB_INT_map;
wire IOSEL_INT_map;
wire C0XX_INT;
wire CFFF_INT;

wire [2:0]  slot_index;
wire        bank_zero_ram_enabled;
wire        ram_enabled = !bank_zero || bank_zero_ram_enabled;
wire        rom_enabled; // Internal Apple firmware read, before boot override
wire        slot_fw_enabled; // External IOSEL/IOSTB, on reads AND writes
wire        exp16_ram_en    = CPU_RW ? EXP16_RAM : EXP16_WRITE;
wire [7:0]  bank_offset     = { 1'b0, SW_BANK_SEL } + 8'd1;
wire [7:0]  addr_ext_16m    = addr_16 ? bank_offset : 8'd0;
wire [10:0] addr_rom_fw_seg = ADDR[11] ? ADDR[10:0] : { 3'b0, ADDR[7:0] };

reg [23:0]  mem_addr_out_reg;

assign IOSTB_N      = ~(slot_fw_enabled & IOSTB_INT_map);
assign IOSEL_N      = ~(slot_fw_enabled & IOSEL_INT_map);
assign C0XX_N       = ~(bank_zero & C0XX_INT);
assign BOOTLDR_N    = ~(SW_BOOTLDR & rom_enabled);

assign addr_12      = (DXXX_INT & exp16_ram_en) ? EXP16_BANK : ADDR[12];
assign MEM_ADDR_OUT = mem_addr_out_reg;

// ROM_EN_N covers both SDRAM firmware areas, but never a write or boot ROM.
// IOSEL_N/IOSTB_N remain bus strobes; do not use them as SDRAM write enables.
assign ROM_EN_N     = ~((rom_enabled & ~SW_BOOTLDR) | (CPU_RW & slot_fw_enabled));
assign RAM_EN_N     = ~ram_enabled;
// RAM reads/writes and firmware reads share SDRAM. I/O, boot overlay reads
// and writes to firmware without Language Card RAM are never SDRAM cycles.
assign SDRAM_N      = RAM_EN_N & ROM_EN_N;

always @(*) begin
    if (!bank_zero) begin
        mem_addr_out_reg  = ADDR;
    end else if( ram_enabled ) begin
        mem_addr_out_reg  = { addr_ext_16m, ADDR[15:13], addr_12, ADDR[11:0] };
    end else if( rom_enabled ) begin
        if (SW_BOOTLDR) begin
            mem_addr_out_reg  = { 12'd0, ADDR[11:0] };
        end else begin
            mem_addr_out_reg  = { FW_ROM_PAGE, ADDR[15:12], ADDR[11:0] };
        end
    end else if (slot_fw_enabled) begin
        mem_addr_out_reg  = { FW_SLOT_PAGE, 1'b0, slot_index, ADDR[11], addr_rom_fw_seg };
    end else if( ~C0XX_N ) begin
        mem_addr_out_reg  = { 16'd0, ADDR[7:0] };
    end else begin
        mem_addr_out_reg  = ADDR;
    end
end

mmu_mem_map u_address_signals (
    .ADDR               (ADDR[15:0]),
    .D_FXXX_INT         (D_FXXX_INT),
    .DXXX_INT           (DXXX_INT),
    .IOSTB_INT          (IOSTB_INT_map),
    .IOSEL_INT          (IOSEL_INT_map),
    .CFFF_INT           (CFFF_INT),
    .C0XX_INT           (C0XX_INT),

    .M_0XXX_BXXX_INT    (M_0XXX_BXXX_INT),
    .M_00_01XX_INT      (M_00_01XX_INT),  
    .M_04_07FF_INT      (M_04_07FF_INT),  
    .M_2_3FFF_INT       (M_2_3FFF_INT)        
);

mmu_addr16 u_mmu_addr16 (
    .PHI_0              (PHI_0),
    .RESET              (RESET),
    .CPU_RW             (CPU_RW),

    .M_0XXX_BXXX_INT    (M_0XXX_BXXX_INT),
    .M_00_01XX_INT      (M_00_01XX_INT),  
    .M_04_07FF_INT      (M_04_07FF_INT),  
    .M_2_3FFF_INT       (M_2_3FFF_INT),     
    .D_FXXX_INT         (D_FXXX_INT),
    .exp16_ram_en       (exp16_ram_en),

    .SW_RAMRD           (SW_RAMRD),
    .SW_RAMWR           (SW_RAMWR),
    .SW_80STORE         (SW_80STORE),
    .SW_HIRES           (SW_HIRES),
    .SW_PAGE2           (SW_PAGE2),
    .SW_ALTZP           (SW_ALTZP),

    .addr_16_out        (addr_16)
);

mmu_mem_select u_mmu_mem_select (
    .CLK              (CLK),
    .PHI_0            (PHI_0),
    .RESET            (RESET),
    .CPU_RW           (CPU_RW),
    .ADDR             (ADDR[15:0]),

    .D_FXXX_INT       (bank_zero & D_FXXX_INT),
    .CFFF_INT         (bank_zero & CFFF_INT),
    .IOSTB_INT        (bank_zero & IOSTB_INT_map),
    .IOSEL_INT        (bank_zero & IOSEL_INT_map),
    .M_0XXX_BXXX_INT  (bank_zero & M_0XXX_BXXX_INT),

    .SW_SLOTXROM      (SW_SLOTXROM),
    .SW_SLOT3ROM      (SW_SLOT3ROM),
    .exp16_ram_en     (exp16_ram_en),

    .slot_index       (slot_index),
    .ram_enabled      (bank_zero_ram_enabled),
    .rom_enabled      (rom_enabled),
    .slot_fw_enabled  (slot_fw_enabled)
);

endmodule
