//-----------------------------------------------------------------------------
//
// Disk II emulator - drive part
//
// This feeds "pre-nibblized" data to the processor.
//
// Original by Stephen A. Edwards, sedwards@cs.columbia.edu
// Write support by (c)2022 Gyorgy Szombathelyi
//
//-----------------------------------------------------------------------------

module drive_ii (
    input  wire        CLK_14M,
    input  wire        CLK_2M,
    input  wire        PHASE_ZERO,
    input  wire        RESET,
    input  wire        DISK_READY,
    input  wire  [7:0] D_IN,          // From 6502
    output wire  [7:0] D_OUT,         // To 6502
    input  wire        DISK_ACTIVE,   // Disk motor on
    input  wire  [3:0] MOTOR_PHASE,
    input  wire        WRITE_MODE,
    input  wire        READ_DISK,     // C08C
    input  wire        WRITE_REG,     // C08F/D
    // Track buffer interface
    output wire  [5:0] TRACK,         // Current track (0-34)
    output wire [12:0] TRACK_ADDR,
    output wire  [7:0] TRACK_DI,
    input  wire  [7:0] TRACK_DO,
    output reg         TRACK_WE,
    input  wire        TRACK_BUSY
);

    reg CLK_2M_D;

    // Current phase of the head. This is in half-steps to assign
    // a unique position to the case, say, when both phase 0 and phase 1 are
    // on simultaneously. phase[7:2] is the track number
    reg [7:0] phase;  // 0 - 139

    reg [12:0] track_byte_addr;
    reg [7:0] data_reg;
    reg reset_data_reg;

    // update_phase process
    always @(posedge CLK_14M or posedge RESET) begin
        reg signed [31:0] phase_change;
        reg signed [31:0] new_phase;
        reg [3:0] rel_phase;

        if (RESET) begin
            phase <= 8'd70;  // Deliberately odd to test reset
        end else begin
            if (DISK_ACTIVE) begin
                phase_change = 0;
                new_phase = phase;
                rel_phase = MOTOR_PHASE;

                case (phase[2:1])
                    2'b00: rel_phase = {rel_phase[1:0], rel_phase[3:2]};
                    2'b01: rel_phase = {rel_phase[2:0], rel_phase[3]};
                    2'b10: ; // null - do nothing
                    2'b11: rel_phase = {rel_phase[0], rel_phase[3:1]};
                endcase

                if (phase[0]) begin  // Phase is odd
                    case (rel_phase)
                        4'b0000: phase_change = 0;
                        4'b0001: phase_change = -3;
                        4'b0010: phase_change = -1;
                        4'b0011: phase_change = -2;
                        4'b0100: phase_change = 1;
                        4'b0101: phase_change = -1;
                        4'b0110: phase_change = 0;
                        4'b0111: phase_change = -1;
                        4'b1000: phase_change = 3;
                        4'b1001: phase_change = 0;
                        4'b1010: phase_change = 1;
                        4'b1011: phase_change = -3;
                        4'b1111: phase_change = 0;
                        default: ; // null
                    endcase
                end else begin  // Phase is even
                    case (rel_phase)
                        4'b0000: phase_change = 0;
                        4'b0001: phase_change = -2;
                        4'b0010: phase_change = 0;
                        4'b0011: phase_change = -1;
                        4'b0100: phase_change = 2;
                        4'b0101: phase_change = 0;
                        4'b0110: phase_change = 1;
                        4'b0111: phase_change = 0;
                        4'b1000: phase_change = 0;
                        4'b1001: phase_change = 1;
                        4'b1010: phase_change = 2;
                        4'b1011: phase_change = -2;
                        4'b1111: phase_change = 0;
                        default: ; // null
                    endcase
                end

                if (new_phase + phase_change <= 0)
                    new_phase = 0;
                else if (new_phase + phase_change > 139)
                    new_phase = 139;
                else
                    new_phase = new_phase + phase_change;

                phase <= new_phase[7:0];
            end
        end
    end

    assign TRACK = phase[7:2];

    // read_head process - Go to the next byte if the counter times out (read)
    // or when a new byte is written
    always @(posedge CLK_14M or posedge RESET) begin
        reg [5:0] byte_delay;  // Accounts for disk spin rate

        if (RESET) begin
            track_byte_addr <= 13'd0;
            byte_delay = 6'd0;
            reset_data_reg <= 1'b0;
            data_reg <= 8'd0;
            CLK_2M_D <= 1'b0;
            TRACK_WE <= 1'b0;
        end else begin
            TRACK_WE <= 1'b0;

            CLK_2M_D <= CLK_2M;
            if (CLK_2M && !CLK_2M_D && DISK_READY && DISK_ACTIVE) begin
                byte_delay = byte_delay - 1'b1;

                if (!WRITE_MODE) begin
                    // read mode
                    if (reset_data_reg) begin
                        data_reg <= 8'd0;
                        reset_data_reg <= 1'b0;
                    end

                    if (byte_delay == 0) begin
                        data_reg <= TRACK_DO;
                        if (track_byte_addr == 13'h19FF)
                            track_byte_addr <= 13'd0;
                        else
                            track_byte_addr <= track_byte_addr + 1'b1;
                    end

                    if (READ_DISK && PHASE_ZERO)
                        reset_data_reg <= 1'b1;
                end else begin
                    // write mode
                    if (WRITE_REG)
                        data_reg <= D_IN;

                    if (READ_DISK && PHASE_ZERO) begin
                        TRACK_WE <= ~TRACK_BUSY;
                        if (track_byte_addr == 13'h19FF)
                            track_byte_addr <= 13'd0;
                        else
                            track_byte_addr <= track_byte_addr + 1'b1;
                    end
                end
            end
        end
    end

    assign D_OUT = data_reg;
    assign TRACK_ADDR = track_byte_addr;
    assign TRACK_DI = data_reg;

endmodule
