# MMU functional coverage review

Reviewed against [`apple2-memory-reference.md`](../../../../docs/docs_architecture/apple2-memory-reference.md),
with the project extensions and reference corrections below. Results use
Verilator 5.045 devel, revision `v5.044-96-g30e6cd909`.

## Assessment

The previous 961,808 checks were useful regression coverage, but did not
establish comprehensive behavior across each address and switch combination.
They sampled most banking modes at 24 addresses, sampled LC modes at seven
addresses, and tested `softswitch` separately from the translator.

The expanded suite passes **49,702,460 address/select observations**, plus
**154,705 connected bus accesses / 469,799 observations**. The latter checks
the real `softswitch` → `mmu_addr` wiring against an independent behavioral
model before the sampling edge, after it, and after the falling edge. No
production RTL changes were needed for this expansion.

## Requirements and tests

| Reference / requirement | Coverage now provided |
| --- | --- |
| §2 address space; §5 combined routing | Every one of the 16,777,216 CPU addresses, read and write, at least once; complete legacy default map and all 255 native banks |
| §3.1 RAMRD/RAMWRT independence | Every `$0000–BFFF` byte × all 64 RAMRD/RAMWRT/80STORE/HIRES/PAGE2/ALTZP combinations × read/write × TKWORKS 0 and 127 |
| §3.2, §3.5 display-buffer exceptions | All text/HGR page-1 bytes, surrounding boundaries, both page-2 areas and general RAM; 80STORE and HIRES precedence included in the full RAM sweep |
| §3.3 zero page and stack | Every `$0000–01FF` byte in the same sweep, both ALTZP values and opposing RAMRD/RAMWRT selections |
| §3.4 internal/slot ROM | Every `$C000–CFFF` byte × 8 saved owners × 2 internal-C8 states × both ROM switches × boot on/off × read/write; no state advancement during this truth-table sweep |
| §3.4, §7.5 slot history | Connected accesses cover all 8 owners × 2 C8 states × 8 ROM/boot modes × 16 slot/CFFF read/write events, then check C8 mapping, native `$01:CFFF` isolation and release |
| §3/§6 soft-switch strobes and qualification | Actual `$C00x`, `$C05x`, `$C08x` accesses drive MMU controls; all 64 memory modes are exercised at TKWORKS 0, 1, 63, 127; C00x reads, disabled cycles and every `$01:C0xx` read/write preserve the memory switches |
| §4 LC data mapping | Every `$D000–FFFF` byte × all 32 LC-bank/read/write/ALTZP/boot states × read/write × TKWORKS 0 and 127, with ordinary RAM switches opposing ALTZP |
| §4 LC extended banking | Seven LC boundary/interior addresses × all 128 TKWORKS values × all 32 LC/ALTZP/boot states × read/write |
| §4.1/§4.2 LC sequencing | All **16 reachable LC control states** × all **32 control events** (16 addresses, read/write): **512/512 bins**, including mirrors, odd writes, even accesses and mixed odd addresses; mappings and status checked afterwards |
| §4.3, §7.6 status | Every `$C011–C01F` status byte compared with model state, correct bit 7 and zero low bits; status reads preserve memory state and return-bus ownership is checked |
| §7.8 reset | Real asynchronous reset assertion without a clock restores switch state; repeated reset recovery during mixed traces; slot/C8 reset also tested in the standalone sweep |
| TKWORKS extension | All 128 values × all 64 ordinary banking modes × 24 RAM boundary/interior addresses × read/write; offset `$01–80` checked |
| Native/direct bank extension | Every byte in all 255 nonzero banks read/write while controls rotate; separate clocked C0/C3/slot/CFFF/ROM accesses in each bank check state isolation |
| Boot extension | Actual `$C04E/$C04F` read/write handover, enabled reset, idle and native-bank isolation, reset-vector alias, internal Cx/high-ROM override and LC/external-slot bypass |
| Stateful histories | 100,000 deterministic mixed operations, seed `0x65816`, including reads/writes, idle phases, native accesses, status, all slot windows, LC operations and repeated reset |
| Storage/VGA packing | Existing pin-level SDRAM bench, 29 memory transactions at each of 100.7/50.35 MHz: firmware load/legacy aliases, LC banks/shared upper RAM, extended AUX, packed AUX/MAIN/AUX/MAIN video word |

All address tests compare the complete translated address and all six selects,
not merely the selected bank. Connected tests also compare switch state,
read-bus ownership and status data. Functional LC bin counts are asserted;
missing a bin fails the run.

## Measured structural coverage

`--coverage-line` produces the following LCOV line and branch counters on the
installed Verilator. These are instrumented executable lines, not every source
line or all possible conditions.

| Production module | Lines hit / instrumented | Branches hit / instrumented |
| --- | ---: | ---: |
| `mmu_addr` | **20/20** | **52/52** |
| `mmu_addr16` | **5/5** | **20/20** |
| `mmu_slot_ctrl` | **11/11** | **30/30** |
| `softswitch` | **93/94** | **18/18** |

The uncovered soft-switch line is its status-case `default` at line 173.
The surrounding guard allows exactly `$11–1F`, and all fifteen values have
explicit case arms. It is unreachable with binary inputs. The report retains
this raw miss and records a reviewed exception; no RTL exclusion or artificial
stimulus was added to inflate the percentage.

`mmu_mem_map` and `mmu_mem_select` use continuous logic for which this run emits
no line/branch counters. They are functionally exercised through `mmu_addr`;
structural coverage for them is **not measured**, rather than 100%.
`MMU_addr12` is an unused standalone module and is not in the tested hierarchy.

The runner fails on a missed instrumented branch, an uncovered reachable line,
or missing expected coverage records. The reviewed default remains visible in
`summary.json`. Line/branch coverage is not toggle coverage, MC/DC, formal
proof, or a percentage of every possible input history.

## Corrections needed when using the architecture reference as an oracle

The reference is reconstructed documentation and has internal conflicts. Its
useful region/routing requirements are tested, with these corrections:

| Reference location | Correction used by tests |
| --- | --- |
| §3 table, §3.4 and §8.1 slot-3 naming/polarity | `$C00A` selects internal C3; `$C00B` selects external slot 3. `$C017` reports **SLOTC3ROM**, 1 = external. The RTL's complementary `SW_INTC3ROM` must not be confused with that stored switch. |
| §3 prose, §6 general strobe wording | `$C000–C00F` banking/mode controls change on **writes**. Reading these addresses does not perform the write strobe. Video and LC accesses have their own read/write rules. |
| §4.2 exact-same-address arming | Any two odd LC reads can enable writing, including different addresses/banks/mirrors. An even LC access disables writing. An odd LC write clears prewrite but preserves an already enabled write latch. Ordinary memory accesses preserve prewrite. |
| §7.8 reset defaults | LC reset selects **bank 2**, ROM reads and **RAM writes enabled**. Slot 3 initially uses internal firmware. |
| §8.3 vs §4.1 `$C080/$C084/$C088/$C08C` | These even controls select **RAM reads, writes disabled**, as §4.1 correctly says; the §8.3 quick table reverses this. |

Cross-checks: [Apple IIe Reference Manual](https://applelogic.org/files/AIIEREF.pdf),
chapters 4/6, and the primary implementations in
[AppleWin Memory.cpp](https://github.com/AppleWin/AppleWin/blob/master/source/Memory.cpp)
and [LanguageCard.cpp](https://github.com/AppleWin/AppleWin/blob/master/source/LanguageCard.cpp).
The original reference document is left unchanged so these discrepancies remain
explicit for review.

Project requirements take precedence for bank `$00` only, TKWORKS `$01–80`,
writable native firmware banks, `$FF`/`$E3` backing addresses, boot aliasing,
last-selected slot ownership, and internal fallback for unclaimed C8/CFFF.
These extensions are not claimed as stock IIe behavior.

## Reproduce and retain evidence

```bash
MMU_COVERAGE_DIR=/tmp/apple_mmu_coverage \
    bash verilog/apple_mmu/tests/run_mmu_tests.sh
```

This runs lint, address/control/connected tests, coverage checks, LC regression
and the two SDRAM integration configurations. The selected directory retains
`mmu.dat`, `system.dat`, `coverage.info` and `summary.json`. Without
`MMU_COVERAGE_DIR`, coverage is summarized during the run and temporary build
and coverage artifacts are removed. The runner uses `verilator`,
`verilator_coverage`, a C++ compiler and Python 3.

## Remaining limits

The coverage is comprehensive for the partitioned address/control behavior
listed above. It does not enumerate the full Cartesian product of every
24-bit address, every control and every history. The fixed random seed gives
repeatable additional histories, not an exhaustive temporal proof.

The connected test checks selects and translation, not actual peripheral data,
an external boot ROM implementation, native CPU instruction execution, or
65816 pin timing/VDA/VPA capture. Status low bits are checked against this RTL's
zero-fill contract, not an analog floating bus. Four-state/X behavior is not
established by the Verilator run.

The SDRAM bench submits selected memory accesses only. The previously reported
missing CPU memory-enable/local-I/O/boot handshake in `apple_vga_memory` and
`sdram_mmu_bridge`, effective PAGE2 under 80STORE, extended-AUX display policy,
and physical FPGA timing still require system-level work. No VGA or SDRAM RTL
was changed in this coverage task.
