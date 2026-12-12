module apple_vga_clock_enables #(
    parameter integer   CLOCK_HZ = 100_700_000
) (
    input wire          clk,
    input wire          reset_n,
    output wire         pixel_ce,
    output reg          cpu_clk,
    output wire         cpu_rise_ce,
    output wire         cpu_fall_ce
);
    localparam integer  BASE_DIV    = (CLOCK_HZ == 50_350_000) ? 1 : 2;
    localparam integer  CPU_DIV     = 48 * BASE_DIV;
    localparam integer  HALF_DIV    = 24 * BASE_DIV;
    localparam [6:0]    LAST_PHASE  = CPU_DIV[6:0] - 7'd1;
    localparam [6:0]    HALF_PHASE  = HALF_DIV[6:0] - 7'd1;
    reg [6:0]           phase;

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            phase   <= 7'd0;
            cpu_clk <= 1'b1;
        end else begin
            phase <= (phase == LAST_PHASE) ? 7'd0 : phase + 7'd1;
            if (phase == HALF_PHASE) cpu_clk <= 1'b0;
            else if (phase == LAST_PHASE) cpu_clk <= 1'b1;
        end
    end

    assign pixel_ce     = reset_n && ((BASE_DIV == 2) ?
                          (phase[1:0] == 2'd3) : phase[0]);
    assign cpu_rise_ce  = reset_n && (phase == LAST_PHASE);
    assign cpu_fall_ce  = reset_n && (phase == HALF_PHASE);

    initial begin
        if (CLOCK_HZ != 100_700_000 && CLOCK_HZ != 50_350_000) begin
            $display("ERROR: apple_vga requires a 100.7 MHz or 50.35 MHz master");
            $finish;
        end
    end
endmodule
