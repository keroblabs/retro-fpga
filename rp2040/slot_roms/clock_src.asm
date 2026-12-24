; Apple Clock Card ROM, ported from apple_c_emulator
; core/images/fw/clock_driver/clock_src.asm (c51e80f).
; Relocatable Cn00-CnFF. ProDOS signature at 00/02/04/06;
; READ Cn08, WRITE Cn0B (A=$A3 selects the clock format).
; IOMEM is always Slot 7, regardless of the clock ROM's own slot.
; GET_CLOCK $20 -> ACK $60, high-bit-set mo,da,dt,hr,mn,sc, NUL.
; Day of week - Sunday=00, Saturday=06. No year in the clock protocol.

        .org $00
        PHP
        LDX #$28
        LDX #$58
        LDX #$70
        PLP
        CLC
        BCC clock_read
        CLC
        BCC clock_write

clock_read:
        PHP
        SEI
        ; Preserve original slot discovery - JSR to an RTS in the monitor
        ; leaves its caller's Cn high byte at $0100,SP. $2B/X = n*16.
        PHA
        JSR $FF58
        TSX
        LDA $0100,X
        ASL
        ASL
        ASL
        ASL
        STA $2B
        TAX
        PLA

        ; Clear the complete expected buffer so an unavailable clock
        ; cannot leave stale date fields from a previous successful call.
        LDY #$11
        LDA #$00
clear_buffer:
        STA $0200,Y
        DEY
        BPL clear_buffer

wait_command:
        BIT $C0F1
        BMI wait_command
        LDA #$20
        STA $C0F1
wait_ack:
        BIT $C0F3
        BPL wait_ack
        LDA $C0F2
        CMP #$60
        BNE read_done

        LDY #$00
wait_byte:
        BIT $C0F3
        BPL wait_byte
        LDA $C0F2
        BEQ read_done
        STA $0200,Y
        INY
        CPY #$11
        BCC wait_byte
        ; Always consume the NUL terminator even after storing 17 bytes.
        ; Drain an overlong response without writing past $0211.
drain:
        BIT $C0F3
        BPL drain
        LDA $C0F2
        BNE drain
read_done:
        PLP
        RTS

clock_write:
        PHP
        SEI
        ; ProDOS calls WRITE with $A3 to select format; this dedicated
        ; ROM exposes that one format, so no RP2040 transaction is needed.
        ; Retain slot discovery and A as in the reference WRITE routine.
        PHA
        JSR $FF58
        TSX
        LDA $0100,X
        ASL
        ASL
        ASL
        ASL
        STA $2B
        TAX
        PLA
        PLP
        RTS

        .org $ff
        .byte $00
