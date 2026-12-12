module mmu_addr16 (
    input           PHI_0,
    input           RESET,
    input           CPU_RW,

    input           D_FXXX_INT,
    input           M_0XXX_BXXX_INT, 
    input           M_00_01XX_INT,  
    input           M_04_07FF_INT,  
    input           M_2_3FFF_INT,   
    input           exp16_ram_en,

    input           SW_RAMRD,
    input           SW_RAMWR,
    input           SW_80STORE,
    input           SW_HIRES,
    input           SW_PAGE2,
    input           SW_ALTZP,

    output          addr_16_out
);

// Translation must settle before the SDRAM bridge accepts the CPU phase.
// Registering only this bit mixed the previous bank with the current address.
// Keep clock/reset ports for compatibility with existing instantiations.
wire _unused_clock_reset = ^{PHI_0, RESET};
wire aux_rd_wr = CPU_RW ? SW_RAMRD : SW_RAMWR;
wire page_override = SW_80STORE &&
                     (M_04_07FF_INT || (M_2_3FFF_INT && SW_HIRES));

assign addr_16_out = M_0XXX_BXXX_INT ?
                        (M_00_01XX_INT ? SW_ALTZP :
                         page_override ? SW_PAGE2 : aux_rd_wr) :
                    (D_FXXX_INT && exp16_ram_en && SW_ALTZP);

endmodule
