> **SUPERSEDED — NOT AUTHORITATIVE**  
> This OCR-derived register list is retained only for source-cleanup/provenance purposes.  
> The canonical Apple IIgs ROM 03 I/O map is [`apple2gs-io-register-reference.md`](apple2gs-io-register-reference.md). If this file conflicts with that reference, the canonical reference wins.

---

# Apple IIGS Soft Switches (Reformatted)

Source: ## Soft Switches section in apple-iigs-fw.md (up to just before # Disassembler/ Mini-Assembler Opcodes).

This is a cleaned, readable version of the soft-switch listing, organized by address.
Some OCR damage exists in the source; unclear items are marked as reserved or noted explicitly.

## Notes

- Write-only soft switches are often control strobes.
- Read-only soft switches usually return status in bit 7 (or full-byte status for some registers).
- For registers with undefined bits, preserve undefined bits when modifying values.

## Core Soft Switch Map (Strictly Sorted by Address)

| Address | Symbol(s) | Purpose |
|---|---|---|
| C000 | KBD, CLR80COL | Keyboard read/status; disable 80-column store strobe. |
| C001 | SET80COL | Enable 80-column store strobe. |
| C002 | RDMAINRAM | Read from main 48K RAM. |
| C003 | RDCARDRAM | Read from alternate (aux/card) 48K RAM. |
| C004 | WRMAINRAM | Write to main 48K RAM. |
| C005 | WRCARDRAM | Write to alternate (aux/card) 48K RAM. |
| C006 | SETSLOTCXROM | Use slot ROM in Cx space. |
| C007 | SETINTCXROM | Use internal ROM in Cx space. |
| C008 | SETSTDZP | Use main zero page and stack. |
| C009 | SETALTZP | Use alternate zero page and stack. |
| C00A | SETINTC3ROM | Enable internal slot 3 ROM. |
| C00B | SETSLOTC3ROM | Enable external slot 3 ROM. |
| C00C | CLR80VID | Disable 80-column hardware display. |
| C00D | SET80VID | Enable 80-column hardware display. |
| C00E | CLRALTCHAR | Normal character set selection. |
| C00F | SETALTCHAR | Alternate character set selection. |
| C010 | KBDSTRB | Clear keyboard strobe/keypressed flag. |
| C011 | RDLCBNK2 | Status: language card bank 2 selected. |
| C012 | RDLCRAM | Status: language card RAM read enabled. |
| C013 | RDRAMRD | Status: alternate RAM read selected. |
| C014 | RDRAMWRT | Status: alternate RAM write selected. |
| C015 | RDCXROM | Status: internal Cx ROM selected. |
| C016 | RDALTZP | Status: alternate zero page/stack selected. |
| C017 | RDC3ROM | Status: slot C3 ROM selected. |
| C018 | RD80COL | Status: 80-column store enabled. |
| C019 | RDVBLBAR | Status: vertical blanking state. |
| C01A | RDTEXT | Status: text mode active. |
| C01B | RDMIX | Status: mixed mode active. |
| C01C | RDPAGE2 | Status: page 2 selected. |
| C01D | RDHIRES | Status: hi-res graphics selected. |
| C01E | ALTCHARSET | Status: alternate character set active. |
| C01F | RD80VID | Status: 80-column hardware active. |
| C020 | (reserved) | Reserved for future expansion. |
| C021 | MONOCOLOR | Monochrome/color select register. |
| C022 | TBCOLOR | Text/background color selection register. |
| C023 | VGCINT | Video Graphics Chip interrupt register. |
| C024 | MOUSEDATA | Mouse X/Y data register (Mega II interface). |
| C025 | KEYMODREG | Keyboard modifier status register. |
| C026 | DATAREG | Keyboard/GLU data register. |
| C027 | KMSTATUS | Keyboard/mouse status register. |
| C028 | ROMBANK | ROM bank select/status. |
| C029 | NEWVIDEO | New video mode control (includes SHR enable-related bits). |
| C02A | (reserved) | Reserved for future expansion. |
| C02B | LANGSEL | Character generator/language select. |
| C02C | CHARROM | Character ROM selection/status. |
| C02D | SLTROMSEL | Slot ROM select register. |
| C02E | VERTCNT | Video counter bits (vertical). |
| C02F | HORIZCNT | Video counter bits (horizontal). |
| C030 | SPKR | Speaker click strobe. |
| C031 | DISKREG | 3.5 inch disk-related control/status. |
| C032 | SCANINT | Scan-line/1-second interrupt control/clear register. |
| C033 | CLOCKDATA | Clock data register. |
| C034 | CLOCKCTL | Clock control register. |
| C035 | SHADOW | Shadowing inhibit/control bits. |
| C036 | CYAREG | Speed and miscellaneous system status/control. |
| C037 | DMAREG | DMA control/status. |
| C038 | SCCBREG | SCC channel B control register. |
| C039 | SCCAREG | SCC channel A control register. |
| C03A | SCCBDATA | SCC channel B data register. |
| C03B | SCCADATA | SCC channel A data register. |
| C03C | SOUNDCTL | Ensoniq sound control register. |
| C03D | SOUNDDATA | Ensoniq sound data register. |
| C03E | SOUNDADRL | Ensoniq sound address pointer (low byte). |
| C03F | SOUNDADRH | Ensoniq sound address pointer (high byte). |
| C040 | (reserved) | Reserved for future expansion. |
| C041 | INTEN | Interrupt-enable register (firmware/Mega II path). |
| C042 | (reserved) | Reserved for future expansion. |
| C043 | (reserved) | Reserved for future expansion. |
| C044 | MMDELTAX | Mega II mouse delta X. |
| C045 | MMDELTAY | Mega II mouse delta Y. |
| C046 | DIAGTYPE, INTFLAG | Diagnostics/interrupt flag register. |
| C047 | CLRVBLINT | Clear VBL and quarter-second interrupt flags. |
| C048 | CLRXYINT | Clear Mega II mouse interrupt flags. |
| C049 | (reserved) | Reserved for future expansion. |
| C04A | (reserved) | Reserved for future expansion. |
| C04B | (reserved) | Reserved for future expansion. |
| C04C | (reserved) | Reserved for future expansion. |
| C04D | (reserved) | Reserved for future expansion. |
| C04E | (reserved) | Reserved for future expansion. |
| C04F | (reserved) | Reserved for future expansion. |
| C050 | TXTCLR | Set graphics mode (not text). |
| C051 | TXTSET | Set text mode (not graphics). |
| C052 | MIXCLR | Disable mixed mode. |
| C053 | MIXSET | Enable mixed mode. |
| C054 | TXTPAGE1 | Select text page 1. |
| C055 | TXTPAGE2 | Select text page 2. |
| C056 | LORES | Select low-resolution graphics. |
| C057 | HIRES | Select high-resolution graphics. |
| C058 | SETAN0 | Set annunciator 0. |
| C059 | CLRAN0 | Clear annunciator 0. |
| C05A | SETAN1 | Set annunciator 1. |
| C05B | CLRAN1 | Clear annunciator 1. |
| C05C | SETAN2 | Set annunciator 2. |
| C05D | CLRAN2 | Clear annunciator 2. |
| C05E | SETAN3 | Set annunciator 3. |
| C05F | CLRAN3 | Clear annunciator 3. |
| C060 | BUTN3 | Pushbutton 3 input/status. |
| C061 | BUTN0 | Pushbutton 0 input/status. |
| C062 | BUTN1 | Pushbutton 1 input/status. |
| C063 | BUTN2 | Pushbutton 2 input/status. |
| C064 | PADDL0 | Paddle input 0. |
| C065 | (reserved) | Reserved/unused in this listing. |
| C066 | (reserved) | Reserved/unused in this listing. |
| C067 | (reserved) | Reserved/unused in this listing. |
| C068 | STATEREG | Memory/video state summary register. |
| C069 | (reserved) | Reserved for future expansion. |
| C06A | (reserved) | Reserved for future expansion. |
| C06B | (reserved) | Reserved for future expansion. |
| C06C | (reserved) | Reserved for future expansion. |
| C06D | TESTREG | Test mode bit register. |
| C06E | CLRTM | Clear test mode strobe. |
| C06F | ENTM | Enable test mode strobe. |
| C070 | PTRIG | Paddle trigger strobe. |
| C071-C07F | (ROM interrupt jump table) | ROM interrupt code jump table region. |
| C080 | LCBANK2 | Language-card control (bank 2 path variant). |
| C081 | ROMIN | Enable ROM read (LC behavior-dependent). |
| C082 | LCBANK2 | Language-card control (bank 2 variant). |
| C083 | LCBANK2 | Language-card control (bank 2 variant). |
| C084 | LCBANK2 | Language-card control (bank 2 variant). |
| C085 | ROMIN | ROM-in behavior variant. |
| C086 | LCBANK2 | Language-card control (bank 2 variant). |
| C087 | LCBANK2 | Language-card control (bank 2 variant). |
| C088 | LCBANK1 | Language-card control (bank 1 variant). |
| C089 | ROMIN | ROM-in behavior variant. |
| C08A | LCBANK1 | Language-card control (bank 1 variant). |
| C08B | LCBANK1 | Language-card control (bank 1 variant). |
| C08C | LCBANK1 | Language-card control (bank 1 variant). |
| C08D | ROMIN | ROM-in behavior variant. |
| C08E | LCBANK1 | Language-card control (bank 1 variant). |
| C08F | LCBANK1 | Language-card control (bank 1 variant). |
| CFFF | CLRROM | Switch out C8 ROMs. |

## Bitmask Notes (Ascending Address)

General convention used by many status switches:

- Bit 7 commonly carries the primary boolean status.
- Bits 6-0 are often undefined or payload-specific unless explicitly documented.

### C000 KBD

- Bit 7: key ready (1 when a key is latched)
- Bits 6-0: keycode value
- Clear strobe via C010 KBDSTRB after read.

### C011-C01F One-bit Status Reads

- For C011, C012, C013, C014, C015, C016, C017, C018, C019, C01A, C01B, C01C, C01D, C01E, C01F:
- Bit 7: 1 = active/true, 0 = inactive/false
- Bits 6-0: not typically used for status interpretation

### C021 MONOCOLOR

- Bit 7: 0 = color enabled, 1 = monochrome
- Bits 6-0: must be 0

### C022 TBCOLOR

- Bits 7-4: text color
- Bits 3-0: background color

| Value | Color |
|---|---|
| 0 | Black |
| 1 | Deep red |
| 2 | Dark blue |
| 3 | Purple |
| 4 | Dark green |
| 5 | Dark gray |
| 6 | Medium blue |
| 7 | Light blue |
| 8 | Brown |
| 9 | Orange |
| A | Light gray |
| B | Pink |
| C | Green |
| D | Yellow |
| E | Aquamarine |
| F | White |

### C023 VGCINT

- Bit 7: VGC interrupt active
- Bit 6: 1-second timer interrupt pending
- Bit 5: scan-line interrupt pending
- Bit 4: external interrupt pending (forced low on Apple IIGS)
- Bit 3: must be 0
- Bit 2: enable 1-second interrupt
- Bit 1: enable scan-line interrupt
- Bit 0: enable external interrupt

### C024 MOUSEDATA

- Bit 7: button status (X read path: button 1; Y read path: button 0)
- Bit 6: delta sign (0 positive, 1 negative)
- Bits 5-0: delta magnitude

### C025 KEYMODREG

- Bit 7: Open-Apple active
- Bit 6: Closed-Apple active
- Bit 5: modifier latch updated without keypress
- Bit 4: keypad key active
- Bit 3: repeat active
- Bit 2: caps lock active
- Bit 1: control key active
- Bit 0: shift key active

### C026 DATAREG

- Normal path: bits 7-0 are keyboard/ADB data byte
- Interrupt-time interpretation used by firmware:
- Bit 6: ABORT valid
- Bit 5: Desk Manager sequence detected
- Bit 4: Flush sequence detected
- Bit 3: SRQ valid
- Bits 2-0: FDB status/data subfield

### C027 KMSTATUS

- Bit 7: mouse register full
- Bit 6: mouse interrupt enable control
- Bit 5: data register full
- Bit 4: data interrupt enable
- Bit 3: key data full (documented unreliable)
- Bit 2: key data interrupt enable (documented unreliable)
- Bits 1-0: implementation-specific/legacy

### C028 ROMBANK

- ROM banking/status control point
- Exact bit map is not fully recoverable from OCR source
- Preserve undocumented bits

### C029 NEWVIDEO

- Bit 7: disable Apple IIe video path (enables SHR path)
- Bit 5: double-hi-res mode (0 color, 1 monochrome)
- Bit 0: bank-1 latch/long-instruction compatibility control
- Bits 6,4,3,2,1: reserved in this listing

### C02B LANGSEL

- Character generator/language selection register
- Source OCR obscures exact per-bit mapping
- Change only documented language bits; preserve unknown bits

### C02D SLTROMSEL

- Bit 7: slot 7 internal(0)/slot ROM(1)
- Bit 6: slot 6 internal(0)/slot ROM(1)
- Bit 5: slot 5 internal(0)/slot ROM(1)
- Bit 4: slot 4 internal(0)/slot ROM(1)
- Bit 3: must be 0
- Bit 2: slot 2 internal(0)/slot ROM(1)
- Bit 1: slot 1 internal(0)/slot ROM(1)
- Bit 0: must be 0

### C031 DISKREG

- Bit 7: 3.5 inch drive head select
- Bit 6: 3.5 inch drive enable
- Bits 5-0: must be 0

### C032 SCANINT

- Bit 7: must be 0
- Bit 6: write 0 to clear 1-second interrupt
- Bit 5: write 0 to clear scan-line interrupt
- Bits 4-0: must be 0

### C033 CLOCKDATA

- Bits 7-0: serial clock data byte
- Meaning depends on transaction sequencing via C034 CLOCKCTL

### C034 CLOCKCTL

- Bit 7: start transfer (set 1), reads 0 when complete
- Bit 6: direction (0 write clock, 1 read clock)
- Bit 5: keep clock chip enable asserted after transfer
- Bit 4: must be 0
- Bits 3-0: control fields (preserve undocumented values)

### C035 SHADOW

- Bit 4: inhibit aux hi-res page shadowing
- Bit 3: inhibit 32K video buffer shadowing
- Bit 2: inhibit hi-res page 2 shadowing
- Bit 1: inhibit hi-res page 1 shadowing
- Bit 0: inhibit text-page shadowing
- Bits 7-5: preserve/implementation-specific

### C036 CYAREG (partial documented)

- Bit 7: system speed (0 slow, 1 fast)
- Bit 2: slot 6 disk motor-on detect status
- Other bits: firmware/hardware control, preserve if unknown

### C037 DMAREG

- Byte-oriented DMA control/status register
- Bit meanings depend on DMA mode/context

### C038-C03B SCC Registers

- SCC control/data bytes
- Bit masks depend on SCC channel register selected

### C03C SOUNDCTL

- Bit 7: busy flag
- Bit 6: access select (0 DOC, 1 RAM)
- Bit 5: auto-increment address pointer enable
- Bit 4: reserved/implementation-specific
- Bits 3-0: volume DAC

### C03D SOUNDDATA

- Bits 7-0: sound data byte read/write

### C03E SOUNDADRL

- Bits 7-0: low byte of sound RAM address pointer

### C03F SOUNDADRH

- Bits 7-0: high byte of sound RAM address pointer

### C041 INTEN

- Bit 7: must be 0
- Bit 6: must be 0
- Bit 5: reserved
- Bit 4: enable quarter-second interrupts
- Bit 3: enable VBL interrupts
- Bit 2: enable Mega II mouse switch interrupts
- Bit 1: enable Mega II mouse movement interrupts
- Bit 0: reserved

### C046 DIAGTYPE / INTFLAG

- Bit 7: diagnostic mode / mouse-button-now flag context-dependent
- Bit 6: mouse-button-last flag in INTFLAG context
- Bit 5: AN3 status
- Bit 4: quarter-second interrupt flag
- Bit 3: VBL interrupt flag
- Bit 2: mouse switch interrupt flag
- Bit 1: mouse movement interrupt flag
- Bit 0: other/IRQ flag (context-specific)

### C047 CLRVBLINT and C048 CLRXYINT

- Strobe clears, not stable packed status bytes
- Use as action writes to clear interrupt flags

### C050-C05F Video and Annunciator Switches

- Action switches, not persistent bitfield registers
- Access toggles/sets mode states (text, graphics, mix, page, lores/hires, annunciators)

### C060-C063 Pushbutton Status

- Bit 7 commonly used as button state indicator
- Bits 6-0 not used for standard button state

### C064 PADDL0

- Paddle/timer read path; value interpretation depends on read timing loop

### C068 STATEREG

- Bit 7: ALTZP status
- Bit 6: PAGE2 status
- Bit 5: RAMRD status
- Bit 4: RAMWRT status
- Bit 3: RDROM status
- Bit 2: LCBNK2 status
- Bit 1: ROMBANK status
- Bit 0: INTCXROM status

### C06D-C070 Test and Paddle Controls

- C06D TESTREG: test mode bit register (device-specific)
- C06E CLRTM: clear test mode strobe
- C06F ENTM: enable test mode strobe
- C070 PTRIG: paddle trigger strobe

### C080-C08F Language Card Controls

- Compatibility control points driven by access patterns
- Select LC bank and RAM/ROM read-write behavior
- Behavior depends on read/write sequence history

## OCR/Source Cleanup Notes

- The source has OCR corruption in a few labels and comments (for example C007 label text and some SCC/sound labels).
- Where symbol names were stable in E-1/E-2, those names were used as canonical.
- Ambiguous entries are preserved as reserved/variant notes rather than guessed.
