# Apple IIe address translation and integration review

`mmu_addr` translates a latched 65816 **24-bit byte address** before the CPU
cache/SDRAM shuffle. Only CPU bank `$00` uses the legacy MMU. Every nonzero
CPU bank passes through with `RAM_EN_N=0`, including `$FF` and `$E3`, so native
code can populate the firmware backing storage. This is deliberately not a
complete IIgs memory map.

## Address map

| CPU bank `$00` address | Selected backing address |
| --- | --- |
| `$0000–$01FF` | Main or AUX according to ALTZP |
| `$0200–$BFFF` | Main/AUX according to RAMRD on reads and RAMWR on writes |
| `$0400–$07FF`, with 80STORE | Main/AUX according to PAGE2, overriding RAMRD/RAMWR |
| `$2000–$3FFF`, with 80STORE and HIRES | Main/AUX according to PAGE2, overriding RAMRD/RAMWR |
| `$C000–$C0FF` | External RTL I/O; output address `$000000–$0000FF` |
| `$Cn00–$CnFF`, external slot `n=1..7` | `$E3:n000–n0FF` |
| `$C800–$CFFE`, external slot `n` latched | `$E3:n800–nFFE` |
| `$C100–$CFFF`, internal firmware selected | `$FF:C100–CFFF`, retaining the CPU offset |
| `$D000–$FFFF`, ROM read | `$FF:D000–FFFF` |
| `$D000–$DFFF`, LC RAM selected | `$00:C000–CFFF` for bank 1; `$00:D000–DFFF` for bank 2; ALTZP substitutes AUX |
| `$E000–$FFFF`, LC RAM selected | `$00:E000–FFFF`, shared between LC banks; ALTZP substitutes AUX |

Main is bank `$00`. AUX is **`{1'b0, SW_BANK_SEL} + 1`**, bank `$01–$80`.
RAMRD/RAMWR do not control zero page, stack, or language-card RAM. LC read
and write selection are independent: reading ROM while writing underlying RAM
is supported. Disabled LC writes select no memory.

The normal high ROM window exposes only the upper 12 KiB at `$FF:D000–FFFF`.
The internal slot fallback also requires the relevant bytes at `$FF:C100–CFFF`;
loading only a 12 KiB ROM will not supply that firmware. Use the corresponding
16 KiB IIe firmware image at `$FF:C000–FFFF` (the `$C000–C0FF` part is not
selected through the legacy ROM window).

Each 4 KiB slot block reserves `$n100–n7FF`; the legacy map cannot access those
bytes. `$E3:0000–0FFF` is never selected by a bank-zero firmware access. Direct
native bank `$E3` accesses can still read/write all backing bytes.

## Slot selection

`SW_SLOTXROM` connects to `softswitch.SW_INTCXROM` (1 = internal).
`SW_SLOT3ROM` connects to `softswitch.SW_SLOTC3ROM` (1 = external), **not** to
its complementary `SW_INTC3ROM` output.

IOSEL translates using the current address, without waiting for a clock. An
external IOSEL access latches the slot at `posedge CLK` when `PHI_0` is high. IOSTB uses that saved
slot. INTCXROM overrides the external window immediately without replacing its
saved owner. Accessing internal `$C3xx` while SLOTC3ROM is clear sets the IIe
internal-C8 latch, even if INTCXROM is set. That latch survives subsequent slot
accesses and switch changes until `$CFFF` or reset.

`$CFFF` releases both the slot and internal-C8 latches; this implementation
uses internal firmware for the releasing access itself. An unclaimed IOSTB
window also uses internal firmware, as requested. That fallback is a project
policy; an unclaimed real IIe slot window need not provide ROM data. There is
no per-slot presence input: external slots 1–7 are assumed to have provisioned
firmware. Nonzero CPU banks cannot set or clear these latches.

## Output selects and boot override

All seven select outputs are active low and combinational address decodes; they
are not phase-qualified strobes. Qualify side effects with a valid CPU access.

| Output | Meaning |
| --- | --- |
| `SDRAM_N` | Any permitted SDRAM CPU access; `RAM_EN_N & ROM_EN_N` |
| `RAM_EN_N` | A permitted SDRAM RAM read/write, including all nonzero CPU banks |
| `ROM_EN_N` | An SDRAM firmware **read**, internal `$FF` or external `$E3` |
| `IOSEL_N`, `IOSTB_N` | External slot selection on either reads or writes; internal firmware suppresses both |
| `C0XX_N` | Bank `$00:C000–C0FF` RTL I/O on either reads or writes |
| `BOOTLDR_N` | Internal firmware read redirected to the FPGA boot ROM |

The SDRAM access condition is `!SDRAM_N`, equivalent to
`!RAM_EN_N || !ROM_EN_N`. Slot-select outputs
must not independently enable SDRAM writes. In particular, an IOSEL/IOSTB
write can select external slot logic while `ROM_EN_N` stays high. Internal
firmware writes never fall through to external slot firmware.

`SW_BOOTLDR` replaces only internal firmware reads; external slot firmware,
LC RAM, ordinary RAM, and direct nonzero-bank accesses remain usable. It
asserts `BOOTLDR_N`, suppresses `ROM_EN_N`, and preserves the existing **4 KiB
boot-ROM alias**, `MEM_ADDR_OUT={12'd0, ADDR[11:0]}`. Thus `$FFFC` reads boot
offset `$FFC`. Disabling the switch restores the Apple firmware address.

Connect `softswitch.SW_BOOTLDR` to the translator's `SW_BOOTLDR` input. The
soft-switch block enables it on reset; a completed read or write to `$C04E`
disables it and `$C04F` enables it, using A0 as the state. These strobes do not
claim the CPU read-data bus. The SoC connects `SW_BANK_SEL` to the soft-switch `$C073` register, which
resets to zero. The translator itself contains no storage controller.

Connect `EXP16_BANK/WRITE/RAM` to `SW_LCBNK2/LCWRT/LCRAM`. The shared soft-switch
block now resets LC state to ROM reads, bank 2, RAM writes enabled. Any two odd
LC reads arm writes, including different addresses/mirrors/banks. An even LC
access disables writes and clears prewrite; an odd LC write clears prewrite
while retaining an already enabled write latch. Other memory accesses preserve
prewrite. Feed `mem_dev_io = !C0XX_N` and pulse `cpu_phi` once per completed CPU
access. The currently active RTL is under `verilog/`; archived/development
copies were not changed.

## SoC integration

[apple_soc_top](../apple_soc_top/README.md) connects the translator, CPU,
peripherals, boot PROM and video/SDRAM controller. `SDRAM_N` drives the new
`cpu_sdram_n` select through `apple_vga_memory` into `sdram_mmu_bridge`;
deselected CPU slots complete without cache activity or SDRAM reads/writes.
The video phase and refresh opportunities remain intact. Existing standalone
all-SDRAM users must tie that input low.

The SoC passes `SW_PAGE2 && !SW_80STORE` to video and raw PAGE2 to this MMU.
The packed display remains MAIN/AUX banks `$00/$01` at `mem_instance=0`;
extended AUX banks selected by `$C073` are CPU storage. `mem_instance` moves
the complete 1 MiB video region and does not independently select an AUX bank.

Connect the raw 24-bit CPU address here, then `MEM_ADDR_OUT` to
`apple_vga_memory.cpu_addr` before the existing shuffle. Translation settles
combinationally before acceptance. `CLK` is the master clock and `PHI_0` is
a one-clock access enable, qualified with `VPA || VDA`, for slot/C8 state.
Do not use the CPU waveform as a generated internal clock. Keep the address
and controls stable through acceptance. Physical CPU/FPGA timing remains
board-level verification work.

## Verification

Run `bash verilog/apple_mmu/tests/run_mmu_tests.sh`:

- Strict Verilog-2005 lint for MMU and soft switches.
- 49,702,460 address/select observations: every CPU address read/write, full
  RAM/LC/firmware address and control crosses, and all 128 AUX bank selections.
- 154,705 connected `softswitch`/MMU bus accesses against an independent model,
  including all 16 reachable LC states and all 512 LC state/event bins,
  status reads, slot/boot handovers, idle/native isolation and mixed histories.
- Measured line/branch coverage with regression checks. Set `MMU_COVERAGE_DIR`
  to retain raw coverage, LCOV and JSON summary files.
- LC tests for every pair of odd LC addresses, mirrors/banks, reset, enable
  qualification, read modes and odd-write latch retention.
- Translator → existing shuffle/cache → pin-level SDRAM model at 100.7 and
  50.35 MHz: real firmware writes and legacy alias reads, both LC banks and
  shared upper RAM, extended AUX, and VGA-compatible packed words. This bench
  submits selected SDRAM accesses; the SoC regression additionally validates
  I/O/boot deselection and return routing with the real CPU.

All of the above passed. The existing soft-switch regression and
`bash verilog/apple_vga/tests/run_vga_tests.sh --memory-only` also passed,
including VGA/SDRAM strict lint at both clocks and all 22 existing video
mode/page/region cases at each clock. Those VGA tests do not instantiate the
new translator and therefore do not establish complete CPU/I/O integration.

Hardware behavior was cross-checked against the MMU/LC control descriptions
in [AppleWin's memory implementation](https://github.com/AppleWin/AppleWin/blob/master/source/Memory.cpp)
and [language-card implementation](https://github.com/AppleWin/AppleWin/blob/master/source/LanguageCard.cpp).
The display/auxiliary soft-switch behavior is also described in the
[Apple IIe Reference Manual](https://applelogic.org/files/AIIEREF.pdf), chapter 4.
The unclaimed-window fallback and writable native firmware banks are project
requirements.

See the [coverage review and reference errata](tests/coverage_review.md) for
the requirements matrix, measured coverage and remaining system-level limits.
