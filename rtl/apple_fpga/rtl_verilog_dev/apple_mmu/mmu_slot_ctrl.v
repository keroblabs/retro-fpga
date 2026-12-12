module mmu_slot_ctrl (
    input          CLK,
    input          PHI_0,
    input          RESET,
    input          IOSEL_INT,
    input          IOSTB_INT,
    input          CFFF_INT,
    input          SW_SLOTXROM,
    input          SW_SLOT3ROM,
    input   [2:0]  ADDR_10_8,

    output [2:0]   slot_index,
    output         rom_fw_enable
);

reg [2:0] slot_index_r;
reg       intc8rom_r;
wire      slot_3_sel = (ADDR_10_8 == 3'd3);
wire      external_iosel = IOSEL_INT && !SW_SLOTXROM &&
                          (SW_SLOT3ROM || !slot_3_sel);

// IOSEL uses the current slot immediately; IOSTB uses the latched owner.
assign slot_index = external_iosel ? ADDR_10_8 : slot_index_r;

// Internal C3 latches internal C8 until CFFF/reset, independently of later
// IOSEL accesses and switch changes. An unclaimed C8 uses Apple firmware,
// rather than the unused E3/slot-0 block. CFFF itself uses this fallback.
assign rom_fw_enable = SW_SLOTXROM ||
                       (IOSEL_INT && slot_3_sel && !SW_SLOT3ROM) ||
                       (IOSTB_INT && (intc8rom_r || (slot_index_r == 3'd0) || CFFF_INT));

always @(posedge CLK or negedge RESET) begin
    if (!RESET) begin
        slot_index_r <= 3'd0;
        intc8rom_r   <= 1'b0;
    end else if (PHI_0 && CFFF_INT) begin
        slot_index_r <= 3'd0;
        intc8rom_r   <= 1'b0;
    end else if (PHI_0 && IOSEL_INT) begin
        if (external_iosel) slot_index_r <= ADDR_10_8;
        if (slot_3_sel && !SW_SLOT3ROM) intc8rom_r <= 1'b1;
    end
end

endmodule
