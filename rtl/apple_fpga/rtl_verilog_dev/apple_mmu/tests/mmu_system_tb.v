// Test-only wiring: real C0xx qualification and soft-switch outputs feed MMU.
module mmu_system_tb (
    input wire clk,
    input wire reset_n,
    input wire cpu_access,
    input wire [23:0] address,
    input wire cpu_rw,
    input wire [6:0] tkworks,
    input wire v_blanking,
    output wire [23:0] mapped_address,
    output wire [5:0] selected,
    output wire [7:0] status_data,
    output wire status_selected,
    output wire [16:0] switch_state
);
    wire ram_n, rom_n, iosel_n, iostb_n, io_n, boot_n;
    wire _unused_intc3rom;
    wire [3:0] _unused_annunciators;
    wire [6:0] _unused_bank_sel;
    wire _unused_sdram_n;
    wire _unused_cassette, _unused_speaker;
    assign selected = ~{boot_n, io_n, iostb_n, iosel_n, rom_n, ram_n};

    softswitch switches (
        .clk(clk), .reset_n(reset_n), .cpu_addr(address[7:0]), .cpu_din(8'h00),
        .cpu_dout(status_data), .cpu_rw(cpu_rw), .cpu_phi(cpu_access),
        .mem_dev_io(!io_n), .v_blanking(v_blanking), .softsw_bus_cs(status_selected),
        .cas_sig_out(_unused_cassette), .speaker_out(_unused_speaker),
        .cas_sig_in(1'b0), .button_0_in(1'b0), .button_1_in(1'b0), .button_2_in(1'b0),
        .paddle_0_in(1'b0), .paddle_1_in(1'b0), .paddle_2_in(1'b0), .paddle_3_in(1'b0),
        .SW_80STORE(switch_state[0]), .SW_RAMRD(switch_state[1]),
        .SW_RAMWRT(switch_state[2]), .SW_INTCXROM(switch_state[3]),
        .SW_ALTZP(switch_state[4]), .SW_SLOTC3ROM(switch_state[5]),
        .SW_INTC3ROM(_unused_intc3rom), .SW_PAGE2(switch_state[6]),
        .SW_BANK_SEL(_unused_bank_sel),
        .SW_HIRES(switch_state[7]), .SW_LCRAM(switch_state[8]),
        .SW_LCBNK2(switch_state[9]), .SW_LCWRT(switch_state[10]),
        .SW_LC_PREWRITE(switch_state[11]), .SW_BOOTLDR(switch_state[12]),
        .SW_TEXT(switch_state[13]), .SW_MIXED(switch_state[14]),
        .SW_80COL(switch_state[15]), .SW_ALTCHARSET(switch_state[16]),
        .SW_AN0(_unused_annunciators[0]), .SW_AN1(_unused_annunciators[1]),
        .SW_AN2(_unused_annunciators[2]), .SW_DHIRES(_unused_annunciators[3])
    );
    mmu_addr map (
        .CLK(clk), .ADDR(address), .EXP16_BANK(switch_state[9]), .EXP16_WRITE(switch_state[10]),
        .EXP16_RAM(switch_state[8]), .SW_RAMRD(switch_state[1]),
        .SW_RAMWR(switch_state[2]), .SW_80STORE(switch_state[0]),
        .SW_HIRES(switch_state[7]), .SW_PAGE2(switch_state[6]),
        .SW_ALTZP(switch_state[4]), .SW_SLOTXROM(switch_state[3]),
        .SW_SLOT3ROM(switch_state[5]), .SW_BANK_SEL(tkworks),
        .SW_BOOTLDR(switch_state[12]), .PHI_0(cpu_access), .RESET(reset_n),
        .CPU_RW(cpu_rw), .RAM_EN_N(ram_n), .ROM_EN_N(rom_n),
        .IOSEL_N(iosel_n), .IOSTB_N(iostb_n), .C0XX_N(io_n),
        .SDRAM_N(_unused_sdram_n), .BOOTLDR_N(boot_n), .MEM_ADDR_OUT(mapped_address)
    );
endmodule
