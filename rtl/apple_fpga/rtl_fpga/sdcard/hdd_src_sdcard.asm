;**********************************************************************
; SD-card HDD slot ROM, 6502 / 65C02 / 65816 emulation mode.
;
; Hardware - spi_sdcard_block.v, $C0F4-$C0FC on the production FPGA.
; Assemble with the same embedded xa assembler as hdd_src_spi_new.asm.
; Output covers $C000-$CEFF; install at offsets $000-$EFF of the slot's
; 4K firmware image. The MMU maps its first page at $Cn00, and its upper
; portion at $C800. Relative branches in the first page stay within that
; page; the handoff to slot_call in expansion ROM uses an absolute JSR.
; No absolute calls/jumps target the relocatable page.
;
; ProDOS parameters - $42 command, $43 unit, $44/$45 RAM buffer,
; $46/$47 logical block. Unit bit 7 selects the second image. Boot uses
; drive 1. STATUS returns that drive's volume size in X/Y, not card capacity.
; FORMAT succeeds without erasing - ProDOS writes the new directory/bitmap.
; Errors - C set, A=$27 (I/O), $28 (missing card/drive), $2B (write protected).
;
; Every public call preserves $3E/$3F, $48-$4F and the input parameters.
; Interrupts are masked during calls to protect expansion-ROM ownership,
; the shared sector buffer and scratch RAM. Caller I/D are restored.
; Calls must not be nested. Reserve at least 64 free stack bytes.
;
; Firmware contract and ProDOS ROM conventions -
; spi_sdcard_implementation.md, sdcard-fedora.md
; prodos8.com/docs/techref/adding-routines-to-prodos/
;**********************************************************************

#define SD_CONTROL          $C0F4
#define SD_COMMAND          $C0F5
#define SD_BUFFER           $C0F6
#define SD_ERROR            $C0F7
#define SD_DIVIDER_LO       $C0F8
#define SD_DIVIDER_HI       $C0F9
#define SD_LENGTH_LO        $C0FA
#define SD_LENGTH_HI        $C0FB

#define STACK_BASE          $0100
#define RTS_ROM_ADDR        $FF58
#define IOSTB_DISABLE       $CFFF
#define BOOT_ADDRESS        $0801

; First MBR partition is 64 MiB of raw data starting at LBA $0800.
; Drive 2 starts 65536 sectors after drive 1. Each final sector is padding.
; Raw application calls bypass both the partition check and this mapping.
#define MBR_P1_TYPE         $DA
#define MBR_P1_START_HI     $08

; Controller clock 100.7 MHz - 125 gives 399.6 kHz during initialization.
; Divider 3 gives 12.5875 MHz afterwards (also safe at 50.35 MHz).
; Recalculate INIT for a different controller clock -
;   ceil(CLOCK_HZ / (2 * 400000)) - 1
#define SD_INIT_DIVIDER     125
#define SD_RUN_DIVIDER      3

; 32 * 65536 busy polls allow >1 s even at a 14 MHz CPU. A normal
; transaction is bounded by the hardware's 200 ms / 1 s deadlines.
; Increase this value if running the CPU faster than 14 MHz.
#define SD_WAIT_OUTER       $20

#define ARG0                $48         ; 32-bit argument/LBA, little endian
#define ARG1                $49
#define ARG2                $4A
#define ARG3                $4B
#define CARD_FLAGS          $4C         ; bit 0 CMD8 accepted, bit 6 CCS, bit 7 legacy
#define WAIT_COUNT          $4D
#define INIT_COUNT          $4E
#define OPERATION           $4F

        .org $C000

; Disk identification - $Cn01=$20, $Cn03=$00, $Cn05=$03.
        LDX #$20
        LDY #$00
        LDX #$03
        STX $3C
        PHP
        SEI
        CLD

; Discover the actual ROM slot from the return address left by JSR/RTS.
        JSR RTS_ROM_ADDR
        TSX
        LDA STACK_BASE,X
        ASL
        ASL
        ASL
        ASL
        TAX
        STX $2B                     ; standard boot slot * 16
        BIT IOSTB_DISABLE           ; read CFFF before entering expansion ROM
        JSR setup_boot_param        ; next slot-page fetch reselects C800
        LDA #$0F
        JSR slot_call               ; absolute call into fixed $C8XX
        BCS boot_failed
        PLP                         ; restore IRQs only in the slot page
        LDX $43                     ; boot block expects slot * 16 in X
        JMP BOOT_ADDRESS
boot_failed:
        PLP
        TYA
        SEC
        RTS                         ; never execute a failed/stale boot read

; ProDOS enters here via the low byte at $CnFF.
entry_point:
        LDA $42
        BMI invalid_command_ex      ; private raw selectors are not ProDOS calls
        BPL slot_entry              ; same relocatable $CnXX page
invalid_command_ex:
        LDA #$04
        BNE slot_entry

; Public stubs must stay in the slot page - applications combine their
; table byte with $Cn to form a callable address, just like ProDOS does.
raw_status_ex:
        LDA #$80
        BMI slot_entry
raw_read_ex:
        LDA #$81
        BMI slot_entry
raw_write_ex:
        LDA #$82
        BMI slot_entry
load_from_sram:
        LDA #$83
        BMI slot_entry
store_to_sram:
        LDA #$84
        BMI slot_entry
card_initialize_ex:
        LDA #$85
        BMI slot_entry
raw_read_ram_ex:
        LDA #$86
        BMI slot_entry
raw_write_ram_ex:
        LDA #$87
        BMI slot_entry

; This wrapper stays in the first 256 bytes, so local branches relocate
; with $CnXX. Only the absolute JSR below crosses into fixed $C8XX.
; Clear the previous slot/internal-C8 latch by READING CFFF here. The
; next instruction fetch is still in $CnXX and selects our expansion ROM.
; BIT preserves A (the operation selector). Mask interrupts through the
; handoff and restore them only after returning to this slot-page wrapper.
slot_entry:
        PHP
        SEI
        CLD
        BIT IOSTB_DISABLE
        JSR slot_call
        BCS slot_error
        PLP
        LDA #$00
        CLC
        RTS
slot_error:
        PLP
        TYA
        SEC
        RTS

;---------------------------------------------------------------------
; Reserved to Special Applications - raw SD access for head-room updates.
;
; Table addresses are $CnF0-$CnF7, NOT the SD I/O at $C0F4-$C0FC.
; Input raw physical sector - $48 (LSB), $49, $4A, $4B (MSB).
; RAM buffer - $44/$45, any byte alignment, exactly 512 bytes.
; All calls return A=0/C clear or an error/C set; inputs are preserved.
;
; F0 - CMD13 card status (replaces flash erase; SD needs no sector erase).
; F1 - Read raw sector to the controller's 512-byte buffer.
; F2 - Write controller buffer to raw sector, then check CMD13 status.
; F3 - Copy 512 bytes from controller buffer to RAM $44/$45.
; F4 - Copy 512 bytes from RAM $44/$45 to controller buffer.
; F5 - Force card initialization (CMD0 onwards), e.g. for recovery.
; F6 - Read raw sector directly to RAM $44/$45.
; F7 - Write RAM $44/$45 directly to raw sector; preferred update call.
;
; F1/F2/F6/F7 accept physical LBAs for BOTH SDSC and SDHC; no bounds or
; partition validation. Raw writes can overwrite the MBR or the FAT volume.
; F2 preserves its input payload while probing/initializing the card.
; CMD13 (F0/F2/F7 and ProDOS WRITE) overwrites buffer byte 0 with status;
; F5 and failed transfers also leave buffer contents unspecified. F3/F4
; only copy data and do not initialize/probe the card. Call F1 then F3,
; or F4 then F2, without an intervening command that changes the buffer.
; This retains the old table's buffer/direct-access roles, but is an SD
; API - the old 4K flash addresses, erase and write-enable ABI do not apply.
;---------------------------------------------------------------------
        .org $C0F0
        .byt raw_status_ex      & $FF
        .byt raw_read_ex        & $FF
        .byt raw_write_ex       & $FF
        .byt load_from_sram     & $FF
        .byt store_to_sram      & $FF
        .byt card_initialize_ex & $FF
        .byt raw_read_ram_ex    & $FF
        .byt raw_write_ram_ex   & $FF

; Reserved to ProDOS. Bit 4 enables drive 2 for the conventional block
; driver. Dynamic size, removable, READ/WRITE/STATUS/FORMAT supported.
        .org $C0FB
        .byte $A1
        .word $0000
        .byte $9F
        .byte entry_point & $FF

        .org $C800

setup_boot_param:
        STX $43
        LDA #$00
        STA $44
        STA $46
        STA $47
        LDA #$08
        STA $45
        LDA #$0F
        STA $42
        RTS

; All public calls use this balanced save/restore path. No persistent
; flags or geometry in screen holes are required, so warm starts are safe.
slot_call:
        TAY
        LDA $3E
        PHA
        LDA $3F
        PHA
        LDA ARG0
        PHA
        LDA ARG1
        PHA
        LDA ARG2
        PHA
        LDA ARG3
        PHA
        LDA CARD_FLAGS
        PHA
        LDA WAIT_COUNT
        PHA
        LDA INIT_COUNT
        PHA
        LDA OPERATION
        PHA
        STY OPERATION
        JSR dispatch
        BCC restore_caller
        TAY                         ; error code; X/Y only defined on success
restore_caller:
        PLA                         ; PLA/STA preserve result carry and X/Y
        STA OPERATION
        PLA
        STA INIT_COUNT
        PLA
        STA WAIT_COUNT
        PLA
        STA CARD_FLAGS
        PLA
        STA ARG3
        PLA
        STA ARG2
        PLA
        STA ARG1
        PLA
        STA ARG0
        PLA
        STA $3F
        PLA
        STA $3E
        RTS

dispatch:
        LDA OPERATION
        BPL dispatch_prodos
        JMP dispatch_raw
dispatch_prodos:
        LDA OPERATION
        CMP #$04
        BCC prodos_valid
        CMP #$0F
        BNE io_error
prodos_valid:
        JSR sd_prepare
        BCS dispatch_done
        JSR validate_layout
        BCS dispatch_done
        LDA OPERATION
        BEQ get_unit_size
        CMP #$03
        BEQ operation_ok            ; no low-level formatting needed on SD
        JSR setup_block_addr
        BCS dispatch_done
        LDA OPERATION
        CMP #$02
        BEQ write_block
        JSR read_sector
        BCS dispatch_done
        JMP load_buffer
write_block:
        JSR store_buffer
        JMP write_sector
operation_ok:
        CLC
dispatch_done:
        RTS
io_error:
        LDA #$27
        SEC
        RTS
no_device:
        LDA #$28
        SEC
        RTS

; Root directory block 2, volume-header TOTAL_BLOCKS at byte $29.
; Read through the hardware buffer so STATUS does not overwrite RAM.
get_unit_size:
        JSR clear_argument
        LDA #$02
        STA ARG0
        JSR add_image_offset
        BCS dispatch_done
        JSR read_sector
        BCS dispatch_done
        JSR reset_buffer
        LDX #$04
header_skip:
        LDA SD_BUFFER
        DEX
        BNE header_skip
        LDA SD_BUFFER
        AND #$F0
        CMP #$F0                    ; volume header, not subdirectory/garbage
        BNE io_error
        JSR reset_buffer
        LDX #$29
size_skip:
        LDA SD_BUFFER
        DEX
        BNE size_skip
        LDA SD_BUFFER
        TAX
        LDA SD_BUFFER
        TAY
        BNE operation_ok
        CPX #$03                    ; must include block 2
        BCC io_error
        CLC
        RTS

; $FFFF is the padding sector, not a ProDOS block on either drive.
setup_block_addr:
        JSR clear_argument
        LDA $46
        STA ARG0
        LDA $47
        STA ARG1
        AND ARG0
        CMP #$FF
        BEQ io_error
add_image_offset:
        ; +$0800 for drive 1, +$010800 for drive 2. ARG0 is unchanged.
        CLC
        LDA ARG1
        ADC #MBR_P1_START_HI
        STA ARG1
        LDA #$00
        ADC #$00
        STA ARG2
        BIT $43
        BPL image_offset_done
        INC ARG2
image_offset_done:
        CLC
        RTS

; No card-detect connection on QMTECH. Check the first MBR entry for each
; ProDOS request rather than relying on layout state from a prior card.
; The FAT partition is never traversed by the ProDOS driver.
validate_layout:
        JSR clear_argument
        JSR read_sector
        BCS layout_done
        JSR reset_buffer
        LDX #$E1                    ; skip 450 bytes to partition 1 type
layout_skip:
        LDA SD_BUFFER
        LDA SD_BUFFER
        DEX
        BNE layout_skip
        LDA SD_BUFFER
        CMP #MBR_P1_TYPE
        BNE layout_invalid
        LDA SD_BUFFER               ; skip ending CHS (unused)
        LDA SD_BUFFER
        LDA SD_BUFFER
        LDX #$00
layout_compare:
        LDA SD_BUFFER
        CMP layout_lba_and_size,X
        BNE layout_invalid
        INX
        CPX #$08
        BNE layout_compare
        LDX #$30                    ; skip from offset 462 to signature at 510
layout_skip_signature:
        LDA SD_BUFFER
        DEX
        BNE layout_skip_signature
        LDA SD_BUFFER
        CMP #$55
        BNE layout_invalid
        LDA SD_BUFFER
        CMP #$AA
        BNE layout_invalid
        CLC
layout_done:
        RTS
layout_invalid:
        JMP no_device
layout_lba_and_size:
        .byt $00,MBR_P1_START_HI,$00,$00,$00,$00,$02,$00

; Preserve the raw LBA across initialization, which uses the argument RAM.
prepare_raw:
        LDA ARG0
        PHA
        LDA ARG1
        PHA
        LDA ARG2
        PHA
        LDA ARG3
        PHA
        JSR sd_prepare
        TAY                         ; retain missing-card error across the pops
        PLA
        STA ARG3
        PLA
        STA ARG2
        PLA
        STA ARG1
        PLA
        STA ARG0
        TYA
        RTS

dispatch_raw:
        CMP #$83
        BEQ raw_load
        CMP #$84
        BEQ raw_store
        CMP #$85
        BNE raw_not_init
        JMP sd_initialize
raw_not_init:
        CMP #$82
        BEQ raw_buffer_write
        JSR prepare_raw
        BCS raw_done
        LDA OPERATION
        CMP #$80
        BNE raw_not_status
        JMP card_status
raw_not_status:
        CMP #$87
        BEQ raw_ram_write
        JSR read_sector
        BCS raw_done
        LDA OPERATION
        CMP #$81
        BNE raw_read_to_ram
        CLC
        RTS
raw_read_to_ram:
        JMP load_buffer
raw_ram_write:
        JSR store_buffer
        JMP write_sector
raw_load:
        JSR wait_idle
        BCS raw_io_error
        JMP load_buffer
raw_store:
        JSR wait_idle
        BCS raw_io_error
        JMP store_buffer
raw_io_error:
        JMP io_error
raw_done:
        RTS

; CMD8/CMD58 overwrite only the first four buffer bytes. Save that prefix
; across card preparation, leaving the remaining 508 payload bytes intact.
raw_buffer_write:
        JSR wait_idle
        BCS raw_io_error
        JSR reset_buffer
        LDA SD_BUFFER
        PHA
        LDA SD_BUFFER
        PHA
        LDA SD_BUFFER
        PHA
        LDA SD_BUFFER
        PHA
        JSR prepare_raw
        BCS raw_write_discard
        TSX
        JSR reset_buffer            ; leaves X unchanged
        LDA $0104,X
        STA SD_BUFFER
        LDA $0103,X
        STA SD_BUFFER
        LDA $0102,X
        STA SD_BUFFER
        LDA $0101,X
        STA SD_BUFFER
        PLA
        PLA
        PLA
        PLA
        JMP write_sector
raw_write_discard:
        TAY
        PLA
        PLA
        PLA
        PLA
        TYA
        SEC
        RTS

;---------------------------------------------------------------------
; SD transport. A=command, ARG0..ARG3=wire argument. command returns the
; actual R1 in A and C clear iff the controller error register is zero.
; It accepts idle R1 for initialization; data paths separately require 0.
; X/Y are scratch. No CFFF access may occur while executing expansion ROM.
;---------------------------------------------------------------------
wait_idle:
        PHA
        LDA #SD_WAIT_OUTER
        STA WAIT_COUNT
        LDX #$00
        LDY #$00
wait_idle_loop:
        BIT SD_CONTROL              ; busy is bit 6, NOT the sign bit
        BVC wait_idle_done
        DEX
        BNE wait_idle_loop
        DEY
        BNE wait_idle_loop
        DEC WAIT_COUNT
        BNE wait_idle_loop
        PLA
        SEC
        RTS
wait_idle_done:
        PLA
        CLC
        RTS

command:
        JSR wait_idle
        BCS command_timeout
        PHA
        LDA #$80
        STA SD_CONTROL
        PLA
        STA SD_COMMAND
        LDA ARG3
        STA SD_COMMAND
        LDA ARG2
        STA SD_COMMAND
        LDA ARG1
        STA SD_COMMAND
        LDA ARG0
        STA SD_COMMAND
        LDA #$40
        STA SD_CONTROL
        JSR wait_idle
        BCS command_timeout
        LDA SD_ERROR
        CMP #$01                    ; C clear only for error zero
        LDA SD_COMMAND              ; preserves carry, returns R1 even on error
        RTS
command_timeout:
        LDA #$FF                    ; cannot be mistaken for legacy R1=$05
        SEC
        RTS

clear_argument:
        LDA #$00
        STA ARG0
        STA ARG1
        STA ARG2
        STA ARG3
        RTS
reset_buffer:
        LDA #$20
        STA SD_CONTROL
        RTS

; Probe OCR on each operation instead of trusting uninitialized screen-
; hole RAM. This also recovers a card left idle by a previous application.
sd_prepare:
        JSR wait_idle
        BCS sd_prepare_error
        LDA SD_CONTROL
        AND #$10
        BNE sd_prepare_present
        JMP no_device
sd_prepare_present:
        JSR clear_argument
        LDA #$00
        STA CARD_FLAGS
        LDA #$3A                    ; CMD58
        JSR command
        BCS sd_initialize
        CMP #$00
        BNE sd_initialize
        JMP check_ocr
sd_prepare_error:
        JMP io_error

sd_initialize:
        JSR wait_idle
        BCS sd_prepare_error
        LDA SD_CONTROL
        AND #$10
        BEQ sd_init_absent
        LDA #SD_INIT_DIVIDER & $FF
        STA SD_DIVIDER_LO
        LDA #SD_INIT_DIVIDER >> 8
        STA SD_DIVIDER_HI
        JSR clear_argument
        STA CARD_FLAGS              ; clear_argument leaves A=0
        LDA #$00                    ; CMD0
        JSR command
        BCS sd_prepare_error
        CMP #$01
        BNE sd_prepare_error
        LDA #$AA
        STA ARG0
        LDA #$01
        STA ARG1
        LDA #$08                    ; CMD8, argument $000001AA
        JSR command
        BCC sd_cmd8_new
        CMP #$05                    ; only this precise error means legacy SD
        BNE sd_prepare_error
        LDA SD_ERROR
        CMP #$09
        BNE sd_prepare_error
        LDA #$80
        STA CARD_FLAGS
        JMP sd_init_poll_start
sd_init_absent:
        JMP no_device
sd_cmd8_new:
        CMP #$01
        BNE sd_prepare_error
        JSR check_length_four
        BCS sd_prepare_error
        JSR reset_buffer
        LDA SD_BUFFER
        BNE sd_prepare_error
        LDA SD_BUFFER
        BNE sd_prepare_error
        LDA SD_BUFFER
        CMP #$01
        BNE sd_prepare_error
        LDA SD_BUFFER
        CMP #$AA
        BNE sd_prepare_error
        LDA #$01
        STA CARD_FLAGS
sd_init_poll_start:
        LDA #$00
        STA $3E                     ; low retry counter, not yet a RAM pointer
        LDA #$10                    ; 4096 CMD55/ACMD41 pairs - >=1.47 s at 400k
        STA INIT_COUNT
sd_init_poll:
        JSR clear_argument
        LDA #$37                    ; CMD55 before EVERY ACMD41 attempt
        JSR command
        BCS sd_init_error
        CMP #$02                    ; R1 can be idle (1) or ready (0)
        BCS sd_init_error
        LDA CARD_FLAGS
        AND #$01
        BEQ sd_init_legacy_arg
        LDA #$40                    ; HCS only after accepted CMD8
        STA ARG3
sd_init_legacy_arg:
        LDA #$29                    ; ACMD41
        JSR command
        BCS sd_init_error
        CMP #$00
        BEQ sd_init_ready
        CMP #$01
        BNE sd_init_error
        DEC $3E
        BNE sd_init_poll
        DEC INIT_COUNT
        BNE sd_init_poll
sd_init_error:
        JMP io_error
sd_init_ready:
        JSR clear_argument
        LDA #$3A                    ; CMD58, now CCS is valid
        JSR command
        BCS sd_init_error
        CMP #$00
        BNE sd_init_error

; OCR - power-up complete, 3.3 V supply range, and capacity addressing.
; Legacy path must not set CCS. A ready-card probe needs no CMD8 replay.
check_ocr:
        JSR check_length_four
        BCS sd_init_error
        JSR reset_buffer
        LDA SD_BUFFER
        STA $3F
        AND #$80
        BEQ sd_init_error
        LDA SD_BUFFER
        AND #$30                    ; OCR bits 20/21 - 3.2-3.4 V
        BEQ sd_init_error
        LDA SD_BUFFER               ; consume the remaining OCR bytes
        LDA SD_BUFFER
        LDA $3F
        AND #$40
        BEQ sd_ocr_capacity_ok
        LDX CARD_FLAGS
        BMI sd_init_error           ; legacy cards cannot advertise CCS
sd_ocr_capacity_ok:
        ORA CARD_FLAGS
        STA CARD_FLAGS
        AND #$40
        BNE sd_speed
        JSR clear_argument
        LDA #$02                    ; CMD16 argument 512 for byte-addressed SD
        STA ARG1
        LDA #$10
        JSR command
        BCS sd_init_error
        CMP #$00
        BNE sd_init_error
sd_speed:
        LDA #SD_RUN_DIVIDER & $FF
        STA SD_DIVIDER_LO
        LDA #SD_RUN_DIVIDER >> 8
        STA SD_DIVIDER_HI
        CLC
        RTS

check_length_four:
        LDA SD_LENGTH_HI
        BNE length_error
        LDA SD_LENGTH_LO
        CMP #$04
        BNE length_error
        CLC
        RTS

; Input is a physical LBA. SDHC/SDXC use it directly; SDSC needs a byte
; address. Reject any overflow before issuing a read/write command.
sector_argument:
        LDA CARD_FLAGS
        AND #$40
        BNE sector_argument_done
        LDX #$09
sector_shift:
        ASL ARG0
        ROL ARG1
        ROL ARG2
        ROL ARG3
        BCS length_error
        DEX
        BNE sector_shift
sector_argument_done:
        CLC
        RTS

read_sector:
        JSR sector_argument
        BCS sector_error
        LDA #$11                    ; CMD17
        JSR command
        BCS sector_error
        CMP #$00
        BNE sector_error
        JMP check_length_sector
write_sector:
        JSR sector_argument
        BCS sector_error
        LDA #$18                    ; CMD24; payload already in controller RAM
        JSR command
        BCS sector_error
        CMP #$00
        BNE sector_error
        JSR check_length_sector
        BCS sector_error
        JMP card_status             ; programming complete AND R2 must be good
check_length_sector:
        LDA SD_LENGTH_HI
        CMP #$02
        BNE length_error
        LDA SD_LENGTH_LO
        BNE length_error
        CLC
        RTS
length_error:
sector_error:
        JMP io_error

card_status:
        JSR clear_argument
        LDA #$0D                    ; CMD13, R1 plus one R2 status byte
        JSR command
        BCS sector_error
        CMP #$00
        BNE sector_error
        LDA SD_LENGTH_HI
        BNE sector_error
        LDA SD_LENGTH_LO
        CMP #$01
        BNE sector_error
        JSR reset_buffer
        LDA SD_BUFFER
        BEQ card_status_ok
        AND #$20                    ; R2 WP_VIOLATION
        BEQ sector_error
        LDA #$2B
        SEC
        RTS
card_status_ok:
        CLC
        RTS

; Two 256-byte loops also handle unaligned RAM buffers correctly.
; Incrementing the pointer high byte preserves the buffer's low byte.
setup_buffer_pointer:
        JSR reset_buffer
        LDA $44
        STA $3E
        LDA $45
        STA $3F
        LDX #$02
        LDY #$00
        RTS
load_buffer:
        JSR setup_buffer_pointer
load_buffer_loop:
        LDA SD_BUFFER
        STA ($3E),Y
        INY
        BNE load_buffer_loop
        INC $3F
        DEX
        BNE load_buffer_loop
        CLC
        RTS
store_buffer:
        JSR setup_buffer_pointer
store_buffer_loop:
        LDA ($3E),Y
        STA SD_BUFFER
        INY
        BNE store_buffer_loop
        INC $3F
        DEX
        BNE store_buffer_loop
        CLC
        RTS

; A backward .org is an assembly error if the expansion-ROM budget is
; exceeded. Keep the original driver's $CEFF endpoint and padding marker.
firmware_end:
        .org $CEFF
        .byte $7F
