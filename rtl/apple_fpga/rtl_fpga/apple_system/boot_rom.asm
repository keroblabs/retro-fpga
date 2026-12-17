; Production W65C02 receiver for the fixed BOOT_DOWNLOAD v1 image.
; FPGA single-stage boot ROM, $FEE0-$FFFF. Derived from the archived
; production direct receiver; scratch is in reserved AUX15.

#define DEST_LO     $00
#define DEST_HI     $01
#define PAGE_COUNT  $02

        * = $FEE0

boot_entry_point:
        SEI
        CLD
        
        BIT $C051          ; text mode
        BIT $C054          ; page 1
        STZ $C00C          ; 40 columns

        LDA #$A0
        LDX #$00
clear_screen:
        STA $0300,X
        STA $0400,X
        STA $0500,X
        STA $0600,X
        STA $0700,X
        INX
        BNE clear_screen

        LDX #$00
print_message:
        LDA message,X
        ORA #$80
        STA $0400,X
        INX
        CPX #$0F
        BNE print_message

        STZ $C000          ; disable 80STORE
        STZ $C002          ; RAMRD MAIN
        STZ $C004          ; RAMWR MAIN
        STZ $C008          ; ALTZP MAIN
        LDA #$0F
        STA $C073          ; select AUX15 / backing bank 16
        STZ $C009          ; ALTZP AUX15
        STZ $C005          ; RAMWR AUX15

        LDX #$FC
        TXS                ; known stack; retain reset stack state through handoff
        STZ DEST_LO

        LDA #$10
        STA $C0F1          ; request BOOT_DOWNLOAD
        JSR receive_byte   ; IOMEM ACK
        CMP #$60
        BNE boot_failed
        JSR receive_byte   ; success status
        BNE boot_failed
        JSR receive_byte   ; BE16 payload length
        CMP #$E0
        BNE boot_failed
        JSR receive_byte
        CMP #$13
        BEQ envelope_ok
boot_failed:
        BRA boot_failed   ; leave the overlay enabled on every error

envelope_ok:
        LDY #$00
        LDX #$00
next_record:
        JSR receive_byte
        CMP record_headers,X
        BNE boot_failed
        AND #$08
        BEQ language_card_2
        BIT $C089          ; LC bank 1, ROM read / RAM write
        BIT $C089
        BRA language_card_ready
language_card_2:
        BIT $C081          ; LC bank 2, ROM read / RAM write
        BIT $C081
language_card_ready:
        INX
        JSR receive_byte
        CMP record_headers,X
        BNE boot_failed
        STA DEST_HI
        INX
        JSR receive_byte
        CMP record_headers,X
        BNE boot_failed
        STA PAGE_COUNT
        INX
copy_page:
        JSR receive_byte
        STA (DEST_LO),Y
        INY
        BNE copy_page
        INC DEST_HI
        DEC PAGE_COUNT
        BNE copy_page
        CPX #$12
        BNE next_record

        JSR receive_byte   ; END is accepted only after all six exact records
        BNE boot_failed

        STZ $C004          ; restore MAIN RAMWR; RAMRD remained MAIN throughout
        STZ $C008          ; ALTZP MAIN
        STZ $C073          ; normal AUX0 selection
        BIT $C082          ; disable language-card writes
        BIT $C082
        LDX #$05
copy_handoff:
        LDA handoff_bytes,X
        STA $0800,X
        DEX
        BPL copy_handoff
        LDA #$34
        PHA                ; establish the reset status flags after clearing registers
        LDA #$00
        TAX
        TAY
        PLP
        JMP $0800

receive_byte:
wait_byte:
        BIT $C0F3          ; wait for actual IOMEM RX-ready flag
        BPL wait_byte
        LDA $C0F2          ; consume exactly one mailbox byte
        RTS

message:
        .byt $31,$53,$54,$20,$42,$4F,$4F,$54,$20,$2D,$20,$57,$41,$49,$54

record_headers:
        .byt $01,$10,$10
        .byt $01,$20,$10
        .byt $01,$40,$40
        .byt $01,$80,$40
        .byt $09,$D0,$10
        .byt $01,$D0,$30

handoff_bytes:
        .byt $9C,$46,$C0,$6C,$FC,$FF

        .dsb $FFFA-*,$00   ; pad to the fixed CPU vector table
        .word boot_failed       ; $FFFA NMI
        .word boot_entry_point  ; $FFFC RESET
        .word boot_failed       ; $FFFE IRQ/BRK
rom_end = * - 1            ; last byte of the image ($FFFF)
