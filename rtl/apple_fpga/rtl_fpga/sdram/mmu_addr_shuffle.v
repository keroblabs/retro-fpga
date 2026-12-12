module mmu_addr_shuffle (
    input  wire [23:0] in_addr,
    output wire [23:0] out_addr
);

    wire shuffle  = (in_addr[19:17] == 3'b000);

    assign out_addr[23:17] = in_addr[23:17];
    assign out_addr[16:1]  = shuffle ? in_addr[15:0] : in_addr[16:1];
    assign out_addr[0]     = shuffle ? ~in_addr[16]  : in_addr[0];

endmodule

