; Test-only raw boot block. The Apple monitor, slot ROM and SD controller
; must fetch it from drive 1, then execute it at $0801 with X=$70.
        .org $0800
        .byte $01
        STX $0311
        JSR check_rti
        LDA $C7FF
        STA $06
        LDA #$C7
        STA $07
        LDA #$03
        STA $44
        LDA #$20
        STA $45                     ; deliberately unaligned buffer $2003
        LDA #$00
        STA $42
        LDA #$70
        STA $43
        JSR driver
        JSR must_succeed
        STX $0312
        STY $0313
        LDA #$F0
        STA $43
        JSR driver
        JSR must_succeed
        STX $0314
        STY $0315

        LDA #$FE                    ; last usable block
        STA $46
        LDA #$FF
        STA $47
        LDA #$01
        STA $42
        LDA #$70
        STA $43
        JSR driver
        JSR must_succeed
        LDA $2003
        STA $0316
        LDA $2202
        STA $0317
        LDA #$F0
        STA $43
        LDA #$02
        STA $42
        JSR driver
        JSR must_succeed
        LDA #$00
        STA $2003
        STA $2202
        LDA #$01
        STA $42
        JSR driver
        JSR must_succeed
        LDA $2003
        STA $0318
        LDA $2202
        STA $0319

        INC $46                     ; $FFFF is the padding on both drives
        LDA #$02
        STA $42
        JSR driver
        JSR must_fail
        STA $031A
        LDA #$70
        STA $43
        LDA #$01
        STA $42
        JSR driver
        JSR must_fail
        STA $031B

        LDA #$00                    ; raw read from physical LBA 0
        STA $48
        STA $49
        STA $4A
        STA $4B
        LDA $C7F6
        STA $06
        JSR driver
        JSR must_succeed
        LDA $2201
        STA $031C
        LDA $2202
        STA $031D

        LDA #$37                    ; fixture now invalidates the MBR
        STA $0320
        LDA $C7FF
        STA $06
        LDA #$00
        STA $42
        JSR driver
        JSR must_fail
        STA $031E
        LDA #$D7
        STA $0310
halt:
        JMP halt

driver:
        JMP ($06)
must_succeed:
        BCS fail
        CMP #$00
        BNE fail
        RTS
must_fail:
        BCC fail
        RTS
check_rti:
        TSX
        STX $0321
        LDA #(rti_return >> 8)
        PHA
        LDA #rti_return & $FF
        PHA
        PHP
        RTI
rti_return:
        TSX
        CPX $0321
        BNE fail
        RTS
fail:
        STA $031F
        LDA #$EE
        STA $0310
        JMP halt

        .org $09FF
        .byte $00