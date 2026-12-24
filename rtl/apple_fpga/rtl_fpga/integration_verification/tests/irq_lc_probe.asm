; Synthetic boot sector - hardware IRQ through auxiliary language-card RAM.
; No Mouse Card ROM or application code is involved.
        .org $0800
        .byte $01
        SEI
        CLD
        LDA #$00
        STA $C008
        STA $C002
        STA $C004
        STA $C073
        STA $0310
        STA $0311
        STA $0312
        BIT $C08B
        BIT $C08B
        ; Main LC vector deliberately differs from the auxiliary vector.
        LDA #fail & $FF
        STA $FFFE
        LDA #(fail >> 8)
        STA $FFFF
        STA $C009
        BIT $C08B
        BIT $C08B
        LDX #$FF
        TXS
        LDX #irq_end-irq_code-1
copy:
        LDA irq_code,X
        STA $FD04,X
        DEX
        BPL copy
        LDA #$04
        STA $FFFE
        LDA #$FD
        STA $FFFF
        LDA #$A5
        STA $0310
        CLI
foreground:
        TSX
        CPX #$FF
        BNE fail
        LDA $0312
        CLC
        ADC #$01
        STA $0312
        JMP foreground
fail:
        LDA #$EE
        STA $0311
stop:
        JMP stop

; Relocated to $FD04; only relative branches and fixed data addresses.
irq_code:
        STA $0313
        STX $0314
        TSX
        CPX #$FC
        BNE irq_fail
        LDA $0101,X
        AND #$14                    ; saved I and B must be clear
        BNE irq_fail
        LDA #$5A
        STA $0311                   ; tell host to release IRQ through SPI
        LDX #$00
delay:
        DEX
        BNE delay                   ; allow wire transaction to complete
        LDX $0314
        LDA $0313
        RTI
irq_fail:
        LDA #$EE
        STA $0311
irq_stop:
        JMP irq_stop-irq_code+$FD04
irq_end:
        .org $09FF
        .byte $00
