;****************************************
; Mouse Slot ROM, ported from apple_c_emulator mouse_src_spi.asm.
; All commands use the fixed Slot 7 IOMEM mailbox; no slot-relative I/O.
; Opcode $31-$3A, raw parameters, ACK $60, then response bytes.
; The final ACK is mandatory even for commands with no payload.
;****************************************

#define IOMEM_TX            $C0F1
#define IOMEM_RX            $C0F2
#define IOMEM_RX_STATUS     $C0F3
#define SAVE_PG0            $45
#define RTS_OPCODE          $60

#define KDB_PORT            $C000
#define KDB_CLEAR           $C010
#define STACK_BASE          $0100
#define IOSTB_DISABLE       $CFFF

#define IRQ_MASK            $0E
#define CLAMP_CHECK         $02
#define CHECK_MODE          $10
#define MODE_DEFAULT        $00
#define STATUS_DEFAULT      $00
#define RTS_ADDR_OFFSET     $06
#define CLAMP_OFFSET        $C0
#define UNDEF_RET_CODE      $03

#define SCREEN_HOLE_0       $03B8
#define SCREEN_HOLE_1       $0438
#define SCREEN_HOLE_2       $04B8
#define SCREEN_HOLE_3       $0538
#define SCREEN_HOLE_4       $05B8
#define SCREEN_HOLE_5       $0638
#define SCREEN_HOLE_6       $06B8
#define SCREEN_HOLE_7       $0738

#define COMMAND_CLAMP       $31
#define COMMAND_INIT        $32
#define COMMAND_SERVE       $33
#define COMMAND_READ        $34
#define COMMAND_CLEAR       $35
#define COMMAND_POS         $36
#define COMMAND_HOME        $37
#define COMMAND_SET         $38
#define COMMAND_COUT        $39
#define COMMAND_CIN         $3A

;----------------------------------------
        .org $C000
;----------------------------------------

        BIT    $FF58         ; set V-Flag
        BVS    init
kswl_addr:
        SEC            ; Mouse-ID
        BCC    init         ; Mouse-ID
        CLV
        BVC    init

        .byt    $01         ; $cx0b Mouse-ID
        .byt    $20         ; $cx0c Mouse-ID

        .byt    undef & $ff
        .byt    undef & $ff
        .byt    undef & $ff
        .byt    undef & $ff
        .byt    $00
jumplist:
        .byt    setmouse   & $ff ; $cx12
        .byt    servemouse & $ff ; $cx13
        .byt    readmouse  & $ff ; $cx14
        .byt    clearmouse & $ff ; $cx15
        .byt    posmouse   & $ff ; $cx16
        .byt    clampmouse & $ff ; $cx17
        .byt    homemouse  & $ff ; $cx18
        .byt    initmouse  & $ff ; $cx19
        .byt    undef      & $ff
        .byt    undef      & $ff
        .byt    undef      & $ff
        .byt    undef      & $ff
        .byt    undef      & $ff
        .byt    undef      & $ff

;----------------------------------------
servemouse:
        PHA
        PHX
        PHY
        PHP
        SEI

        ; IRQ handlers can run with language-card RAM mapped over $FF58
        ; (e.g. MultiScribe). Do not call the monitor ROM. Use the
        ; reference driver's temporary zero-page RTS, restoring the
        ; original byte before any mailbox traffic.
        LDA     SAVE_PG0
        PHA
        LDA     #RTS_OPCODE
        STA     SAVE_PG0
        JSR     SAVE_PG0
        TSX
        LDA     STACK_BASE,x
        TAX
        PLA
        STA     SAVE_PG0

base_wait_free:
        BIT     IOMEM_TX
        BMI     base_wait_free
        LDA     #COMMAND_SERVE
        STA     IOMEM_TX
base_wait_ack:
        BIT     IOMEM_RX_STATUS
        BPL     base_wait_ack
        LDA     IOMEM_RX              ; ACK, IRQ level already updated
base_get_data_loop:
        BIT     IOMEM_RX_STATUS
        BPL     base_get_data_loop
        LDA     IOMEM_RX

        STA     SCREEN_HOLE_6,x         ; status (local) $778+n
        AND     #IRQ_MASK               ; mask interrupt bits
        BEQ     no_mouse_irq
        PLP
        CLC
        BCC     serve2
no_mouse_irq:
        PLP
        SEC
serve2:
        PLY
        PLX
        PLA
        RTS
;----------------------------------------
readmouse:
        ; Keep the command and its reply together if a mouse IRQ fires.
        PHP
        SEI
        BIT     IOSTB_DISABLE
        JSR     read_mouse_exp
        PLP
        RTS

;----------------------------------------
init:
        PHP
        SEI
        STA     IOSTB_DISABLE
        JSR     cincout_exp
        PLP
        ORA     #$00                 ; restore result N/Z without changing I
        RTS
;----------------------------------------
setmouse:
        CMP     #CHECK_MODE
        BCS     invalid_arg
        PHP
        SEI
        BIT     IOSTB_DISABLE
        JSR     set_mouse_exp
        PLP
        CLC
        RTS

;----------------------------------------
clampmouse:
        CMP     #CLAMP_CHECK
        BCS     invalid_arg
        PHP
        SEI
        BIT     IOSTB_DISABLE
        JSR     clamp_mouse_exp
        PLP
        CLC
        RTS
;----------------------------------------
initmouse:
        PHP
        SEI
        BIT     IOSTB_DISABLE
        JSR     init_mouse_exp
        PLP
        RTS
;----------------------------------------
clearmouse:
        PHP
        SEI
        BIT     IOSTB_DISABLE
        JSR     clear_mouse_exp
        PLP
        RTS
;----------------------------------------
posmouse:
        PHP
        SEI
        BIT     IOSTB_DISABLE
        JSR     pos_mouse_exp
        PLP
        RTS
;----------------------------------------
homemouse:
        PHP
        SEI
        BIT     IOSTB_DISABLE
        JSR     home_mouse_exp
        PLP
        RTS
;----------------------------------------
undef:
        LDX     #UNDEF_RET_CODE
invalid_arg:
        SEC
        RTS

;----------------------------------------
        .org    $c0fb
        .byt    $d6         ; Mouse ID

        .org    $c0ff
        .byt    $01         ; Mouse ID
;----------------------------------------
        .org $C800

;----------------------------------------
exp_send_data:
        BIT     IOMEM_TX
        BMI     exp_send_data
        STA     IOMEM_TX
exp_send_data_loop:
        BIT     IOMEM_TX
        BMI     exp_send_data_loop
        RTS
;----------------------------------------
exp_get_data:
        BIT     IOMEM_RX_STATUS
        BPL     exp_get_data
        LDA     IOMEM_RX
        RTS
;----------------------------------------
; For commands with no payload this also waits for completion.
exp_ack:
        JSR     exp_get_data
        RTS
;----------------------------------------
read_mouse_exp:
        PHA
        LDA     #COMMAND_READ
        JSR     exp_send_data       ; send command
        JSR     exp_ack

        JSR     exp_get_data
        STA     SCREEN_HOLE_0,x     ; posXL

        JSR     exp_get_data
        STA     SCREEN_HOLE_1,x     ; posYL

        JSR     exp_get_data
        STA     SCREEN_HOLE_2,x     ; posXH

        JSR     exp_get_data
        STA     SCREEN_HOLE_3,x     ; posYH

        JSR     exp_get_data
        STA     SCREEN_HOLE_6,x     ; status

        PLA
        RTS

home_mouse_exp:
        PHA
        LDA     #COMMAND_HOME
        JSR     exp_send_data       ; send command
        JSR     exp_ack
        PLA
        RTS

set_mouse_exp:
        PHA
        LDA     #COMMAND_SET
        JSR     exp_send_data           ; set mode
        PLA
        PHA
        STA     SCREEN_HOLE_7,x         ; mode (local)
        JSR     exp_send_data           ; mode (device)
        JSR     exp_ack
        LDA     #STATUS_DEFAULT
        STA     SCREEN_HOLE_6,x         ; status (local)
        PLA
        RTS

clamp_mouse_exp:
        PHA
        LDA     #COMMAND_CLAMP          ; clamp mouse
        JSR     exp_send_data

        LDA     SCREEN_HOLE_0+CLAMP_OFFSET ; posXL
        JSR     exp_send_data

        LDA     SCREEN_HOLE_1+CLAMP_OFFSET ; posYL
        JSR     exp_send_data

        LDA     SCREEN_HOLE_2+CLAMP_OFFSET ; posXH
        JSR     exp_send_data

        LDA     SCREEN_HOLE_3+CLAMP_OFFSET ; posYH
        JSR     exp_send_data

        PLA
        PHA
        JSR     exp_send_data           ; 0/1
        JSR     exp_ack
        PLA
        RTS

pos_mouse_exp:
        PHA
        LDA     #COMMAND_POS            ; pos mouse
        JSR     exp_send_data

        LDA     SCREEN_HOLE_0,x         ; posXL
        JSR     exp_send_data

        LDA     SCREEN_HOLE_1,x         ; posYL
        JSR     exp_send_data

        LDA     SCREEN_HOLE_2,x         ; posXH
        JSR     exp_send_data

        LDA     SCREEN_HOLE_3,x         ; posYH
        JSR     exp_send_data

        JSR     exp_ack
        ; Read back the coordinates after the controller clamps them.
        JSR     exp_get_data
        STA     SCREEN_HOLE_0,x
        JSR     exp_get_data
        STA     SCREEN_HOLE_1,x
        JSR     exp_get_data
        STA     SCREEN_HOLE_2,x
        JSR     exp_get_data
        STA     SCREEN_HOLE_3,x

        PLA
        RTS

init_mouse_exp:
        PHA
        LDA     #COMMAND_INIT
        JSR     exp_send_data         ; send command
        JSR     exp_ack

        LDA     #$00
        STA     SCREEN_HOLE_0,x     ; posXL
        STA     SCREEN_HOLE_1,x     ; posYL
        STA     SCREEN_HOLE_2,x     ; posXH
        STA     SCREEN_HOLE_3,x     ; posYH

        LDA     #STATUS_DEFAULT
        STA     SCREEN_HOLE_6,x     ; status

        LDA     #MODE_DEFAULT
        STA     SCREEN_HOLE_7,x     ; mode

        PLA
        RTS

clear_mouse_exp:
        PHA
        LDA     #COMMAND_CLEAR
        JSR     exp_send_data       ; send command
        JSR     exp_ack

        LDA     #$00
        STA     SCREEN_HOLE_0,x     ; posXL
        STA     SCREEN_HOLE_1,x     ; posYL
        STA     SCREEN_HOLE_2,x     ; posXH
        STA     SCREEN_HOLE_3,x     ; posYH
        PLA
        RTS

cincout_exp:
        PHY
        PHX
        PHA
        PHP
        SEI
        TSX
        TXA
        CLC
        ADC     #RTS_ADDR_OFFSET
        TAX
        LDA     STACK_BASE,x
        TAX
        ASL
        ASL
        ASL
        ASL
        TAY
        PLP
        BVC     cinorcout     ; call second time?
        LDA     $38         ; KSWL (IN-vector low)
        BNE     cout
        TXA
        EOR     $39
        BNE     cout
        LDA     #kswl_addr & $ff
        STA     $38         ; KSWL (IN-vector low)
        BNE     cin
cinorcout:
        BCS     cin
cout:
        LDA     #COMMAND_COUT
        JSR     exp_send_data
        PLA                         ; original output byte
        PHA
        JSR     exp_send_data
        JSR     exp_ack
        PLA
        PLX
        PLY
        RTS
cin:
        PLA
        PLX
wait_for_char:
        PHP
        SEI
        LDA     #COMMAND_CIN
        JSR     exp_send_data
        JSR     exp_ack
        JSR     exp_get_data     ; get character
        PLP
        CMP     #$00
        BNE     has_char
        LDA     KDB_PORT
        BPL     wait_for_char
        BIT     KDB_CLEAR
        CLC
        BCC     exit_char
has_char:
        CMP     #$2B
        BNE     has_char_2
        LDY     KDB_PORT
        BPL     has_char_2
        LDA     #$2D
has_char_2:
        CMP     #$0A
        BNE     or_char
        LDA     #$0D
or_char:
        ORA     #$80
exit_char:
        PLY
        RTS
