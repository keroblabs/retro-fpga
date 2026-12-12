//-----------------------------------------------------------------------------
//
// Disk II emulator
//
// This feeds "pre-nibblized" data to the processor.
//
// Original by Stephen ADDR. Edwards, sedwards@cs.columbia.edu
// Write and 2 disks support by (c)2022 Gyorgy Szombathelyi
//
//-----------------------------------------------------------------------------
//
// Each track is represented as 0x1A00 bytes
// Each disk image consists of 35 * 0x1A00 bytes = 0x38A00 (227.5 K)
//
// X = $60 for slot 6
//
//  Off          On
// C080,X      C081,X        Phase 0  Head Stepper Motor Control
// C082,X      C083,X        Phase 1
// C084,X      C085,X        Phase 2
// C086,X      C087,X        Phase 3
// C088,X      C089,X        Motor On
// C08A,X      C08B,X        Select Drive 2 (select drive 1 when off)
// C08C,X      C08D,X        Q6  (Shift/load?)
// C08E,X      C08F,X        Q7  (Write request to drive)
//
//
// Q7 Q6
// 0  0  Read
// 0  1  Sense write protect
// 1  0  Write
// 1  1  Load Write Latch
//
// Reading a byte:
//        LDA $C08E,X  set read mode
// ...
// READ   LDA $C08C,X
//        BPL READ
//
// Sense write protect:
//   LDA $C08D,X
//   LDA $C08E,X
//   BMI PROTECTED
//
// Writing
//   STA $C08F,X   set write mode
//   CMP $C08C,X   shift byte to disk
//   ..
//   LDA DATA
//   STA $C08D,X   load byte to write
//   CMP $C08C,X   shift byte to disk
//
// Data bytes must be written in 32 cycle loops.
//
// There are 70 phases for the head stepper and and 35 tracks,
// i.e., two phase changes per track.
//
// The disk spins at 300 rpm; one new bit arrives every 4 us
// The processor's clock is 1 MHz = 1 us, so it takes 8 * 4 = 32 cycles
// for a new byte to arrive
//
// This corresponds to dividing the 2 MHz signal by 64 to get the byte clock
//
//-----------------------------------------------------------------------------

module disk_ii (
    input  wire        CLK_14M,
    input  wire        CLK_2M,
    input  wire        PHASE_ZERO,
    input  wire        DEVICE_SELECT,   // e.g., C0E0 - C0EF I/O locations
    input  wire        RESET,
    input  wire  [1:0] DISK_READY,
    input  wire  [3:0] ADDR,
    input  wire  [7:0] D_IN,            // From 6502
    output wire  [7:0] D_OUT,           // To 6502
    output wire        D1_ACTIVE,       // Disk 1 motor on
    output wire        D2_ACTIVE,       // Disk 2 motor on
    input  wire  [1:0] WP,
    // Track buffer interface disk 1
    output wire  [5:0] TRACK1,          // Current track (0-34)
    output wire [12:0] TRACK1_ADDR,     // (8192 bytes per track) * 35 tracks = 0x38A00
    output wire  [7:0] TRACK1_DI,
    input  wire  [7:0] TRACK1_DO,
    output wire        TRACK1_WE,
    input  wire        TRACK1_BUSY,
    // Track buffer interface disk 2
    output wire  [5:0] TRACK2,          // Current track (0-34)
    output wire [12:0] TRACK2_ADDR,     // (8192 bytes per track) * 35 tracks = 0x38A00
    output wire  [7:0] TRACK2_DI,
    input  wire  [7:0] TRACK2_DO,
    output wire        TRACK2_WE,
    input  wire        TRACK2_BUSY
);

    reg [3:0] motor_phase;
    reg drive_on;
    reg drive_real_on;  // 1 sec delay for turning off the drive
    reg drive2_select;
    reg q6, q7;
    reg CLK_2M_D;

    wire [7:0] d_out1;
    wire [7:0] d_out2;

    wire [7:0] data_reg;
    wire read_disk;     // When C08C accessed
    wire write_reg;
    wire write_mode;
    wire wp_wire;

    // interpret_io process
    always @(posedge CLK_14M) begin
        if (RESET) begin
            motor_phase <= 4'b0000;
            drive_on <= 1'b0;
            drive2_select <= 1'b0;
            q6 <= 1'b0;
            q7 <= 1'b0;
        end else begin
            if (DEVICE_SELECT) begin
                if (!ADDR[3]) begin  // C080 - C087
                    motor_phase[ADDR[2:1]] <= ADDR[0];
                end else begin
                    case (ADDR[2:1])
                        2'b00: drive_on <= ADDR[0];       // C088 - C089
                        2'b01: drive2_select <= ADDR[0]; // C08A - C08B
                        2'b10: q6 <= ADDR[0];            // C08C - C08D
                        2'b11: q7 <= ADDR[0];            // C08E - C08F
                    endcase
                end
            end
        end
    end

    // drive_on_delay process
    always @(posedge CLK_14M or posedge RESET) begin
        reg [23:0] spindown_delay;
        reg drive_on_old;

        if (RESET) begin
            spindown_delay = 24'd0;
            drive_real_on <= 1'b0;
            drive_on_old = 1'b0;
        end else begin
            if (spindown_delay != 0) begin
                spindown_delay = spindown_delay - 1'b1;
                if (spindown_delay == 0)
                    drive_real_on <= 1'b0;
            end

            if (drive_on) begin
                spindown_delay = 24'd0;
                drive_real_on <= 1'b1;
            end else if (drive_on_old) begin
                spindown_delay = 24'd14000000;  // 1 sec delay
            end

            drive_on_old = drive_on;
        end
    end

    assign D1_ACTIVE = drive_real_on & ~drive2_select;
    assign D2_ACTIVE = drive_real_on & drive2_select;
    assign write_mode = q7;

    assign read_disk = (DEVICE_SELECT && (ADDR[3:0] == 4'hC)) ? 1'b1 : 1'b0;  // C08C
    assign write_reg = (DEVICE_SELECT && (ADDR[3:2] == 2'b11) && ADDR[0]) ? 1'b1 : 1'b0;  // C08F/D
    assign wp_wire = motor_phase[1] | (WP[0] & ~drive2_select) | (WP[1] & drive2_select);

    assign D_OUT = (q6 == 1'b0) ? data_reg : {wp_wire, 7'b0000000};
    assign data_reg = drive2_select ? d_out2 : d_out1;

    // Drive 1 instance
    drive_ii drive_1 (
        .CLK_14M      (CLK_14M),
        .CLK_2M       (CLK_2M),
        .PHASE_ZERO   (PHASE_ZERO),
        .RESET        (RESET),
        .DISK_READY   (DISK_READY[0]),
        .D_IN         (D_IN),           // From 6502
        .D_OUT        (d_out1),         // To 6502
        .DISK_ACTIVE  (D1_ACTIVE),      // Disk motor on
        .MOTOR_PHASE  (motor_phase),
        .WRITE_MODE   (write_mode),
        .READ_DISK    (read_disk),      // C08C
        .WRITE_REG    (write_reg),      // C08F/D
        // Track buffer interface
        .TRACK        (TRACK1),         // Current track (0-34)
        .TRACK_ADDR   (TRACK1_ADDR),
        .TRACK_DI     (TRACK1_DI),
        .TRACK_DO     (TRACK1_DO),
        .TRACK_WE     (TRACK1_WE),
        .TRACK_BUSY   (TRACK1_BUSY)
    );

    // Drive 2 instance
    drive_ii drive_2 (
        .CLK_14M      (CLK_14M),
        .CLK_2M       (CLK_2M),
        .PHASE_ZERO   (PHASE_ZERO),
        .RESET        (RESET),
        .DISK_READY   (DISK_READY[1]),
        .D_IN         (D_IN),           // From 6502
        .D_OUT        (d_out2),         // To 6502
        .DISK_ACTIVE  (D2_ACTIVE),      // Disk motor on
        .MOTOR_PHASE  (motor_phase),
        .WRITE_MODE   (write_mode),
        .READ_DISK    (read_disk),      // C08C
        .WRITE_REG    (write_reg),      // C08F/D
        // Track buffer interface
        .TRACK        (TRACK2),         // Current track (0-34)
        .TRACK_ADDR   (TRACK2_ADDR),
        .TRACK_DI     (TRACK2_DI),
        .TRACK_DO     (TRACK2_DO),
        .TRACK_WE     (TRACK2_WE),
        .TRACK_BUSY   (TRACK2_BUSY)
    );

endmodule
