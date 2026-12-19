module apple_system_iomem(
    input           RESET,
    input           clk,
    input           cpu_rise_ce,
    input           CPU_RW,
    input  [1:0]    ADDR,

    input           D7_c01x,
    input           D7_c06x,
    input           AN3,    

    input           C01X_N,
    input           C010_N,
    input           C06X_N,
    input           IOMEM_N,
    input           KBDSEL_n,
    input           DHIRES_state_n,

    input  [7:0]    dbus_in,
    output [7:0]    dbus_out,

    output          dbus_en,

    ///////////////////////////////////////

    output [7:0]    reg_wr_data,

    input  [6:0]    reg_kbd_data,
    input  [7:0]    reg_rd_data,
    
    output reg      reg_wr_pending_set,
    output reg      reg_rd_pending_clr,
    output reg      reg_kbd_pending_clr,

    input           reg_wr_pending_state,
    input           reg_rd_pending_state,
    input           reg_kbd_pending_state
);

assign          dbus_out            = dbus_out_x;
assign          reg_wr_data         = reg_out_r;
assign          dbus_en             = dbus_en_int;

reg [7:0]       reg_out_r,          reg_out_x;
reg [7:0]       dbus_out_x;
// Retain the last valid keyboard value after clearing the strobe. Never
// sample a new asynchronous payload before its synchronized request.
reg [6:0]       kbd_data_last;

wire [6:0]      keyboard_read_data  = reg_kbd_pending_state ? reg_kbd_data : kbd_data_last;
wire            D7_status_en        = ~(C06X_N & DHIRES_state_n);

reg             dbus_en_int;
reg             D7_status_line;

always @(*) begin
    if (~C06X_N)                D7_status_line          = D7_c06x;
    else if (~DHIRES_state_n)   D7_status_line          = AN3;
    else                        D7_status_line          = 1'b0;
end

always @(*) begin
    reg_out_x           = reg_out_r;

    // Local data is selected by the system read mux at CPU capture.
    dbus_out_x          = 8'b0;
    dbus_en_int         = 1'b1;

    reg_wr_pending_set      = 1'b1;
    reg_rd_pending_clr      = 1'b1;
    reg_kbd_pending_clr     = 1'b1;

    if (~IOMEM_N) begin
        if (ADDR[1:0] == 2'b01) begin
            dbus_en_int             = 1'b0;
            if (~CPU_RW) begin
                if (~reg_wr_pending_state) begin
                    reg_out_x           = dbus_in;
                    reg_wr_pending_set  = 1'b0;
                end
            end else begin
                dbus_out_x          = { reg_wr_pending_state, 7'b0 };
            end
        end else if (ADDR[1:0] == 2'b10) begin
            if (CPU_RW) begin
                dbus_en_int         = 1'b0;
                dbus_out_x          = reg_rd_pending_state ? reg_rd_data : 8'd0;
                reg_rd_pending_clr  = ~reg_rd_pending_state;
            end
        end else if (ADDR[1:0] == 2'b11) begin
            if (CPU_RW) begin
                dbus_en_int         = 1'b0;
                dbus_out_x          = { reg_rd_pending_state, 7'b0 };
            end
        end
    end else if(~KBDSEL_n) begin
        if (CPU_RW) begin
            dbus_en_int             = 1'b0;
            dbus_out_x              = { reg_kbd_pending_state, keyboard_read_data };
        end
    end else if (~C01X_N) begin
        // C010 reads AKD in D7; C011-C01F read their status switch.
        // All C00x/C01x reads retain the last keyboard character.
        if (CPU_RW) begin
            dbus_en_int             = 1'b0;
            dbus_out_x              = { D7_c01x, keyboard_read_data };
        end
        // Reading C010 or writing any C01x consumes only the strobe.
        if ((!CPU_RW || !C010_N) && reg_kbd_pending_state)
            reg_kbd_pending_clr     = 1'b0;
    end else if (CPU_RW && D7_status_en) begin
        dbus_out_x                  = { D7_status_line, 7'b0 };
        dbus_en_int                 = 1'b0;
    end
end

// The FPGA CPU interface presents address and write data before cpu_rise_ce.
always @(posedge clk) begin
    if (~RESET) begin
        kbd_data_last <= 7'd0;
        reg_out_r <= 8'd0;
    end else if (cpu_rise_ce) begin
        reg_out_r <= reg_out_x;
        if (reg_kbd_pending_state) kbd_data_last <= reg_kbd_data;
    end
end
endmodule
