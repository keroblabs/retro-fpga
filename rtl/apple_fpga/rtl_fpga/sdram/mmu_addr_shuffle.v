module mmu_addr_shuffle (
    input  wire [23:0] in_addr,
    output wire [23:0] out_addr
);

    // Only MAIN and AUX0 participate in the video interleave.
    // AUX1..AUX15 and other SDRAM backing addresses remain linear.
    wire shuffle  = (in_addr[23:17] == 7'b0000000);

    assign out_addr[23:17] = in_addr[23:17];
    assign out_addr[16:1]  = shuffle ? in_addr[15:0] : in_addr[16:1];
    assign out_addr[0]     = shuffle ? ~in_addr[16]  : in_addr[0];

endmodule

