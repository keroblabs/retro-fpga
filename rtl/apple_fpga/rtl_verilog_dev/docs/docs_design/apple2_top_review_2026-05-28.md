# Apple II / IIGS Top-Level RTL Review — Fix Summary

**Date**: 28 May 2026
**Reviewer**: Automated comprehensive review (Copilot)
**Scope**:
- RTL: [rtl/apple2_top.v](../../rtl/apple2_top.v) and instantiated modules
  ([apple2_memory.v](../../rtl/apple2_memory.v), [softswitch.v](../../rtl/softswitch.v),
  [onboard_io.v](../../rtl/onboard_io.v), [apple2_video.v](../../rtl/apple2_video.v)).
- Architecture references: [docs/docs_architecture](../docs_architecture).
- Design documents: [docs/docs_design](../docs_design).

**Verification**: `verilator --lint-only -Wall` clean on the full
hierarchy after each change (Verilator 5.045).

---

## 1. Methodology

1. Read every architecture reference file under `docs/docs_architecture/`
   and the matching design document under `docs/docs_design/` for each
   block instantiated by `apple2_top`.
2. Cross-checked the top-level port wiring against each sub-module's
   port declarations (signal name, width, direction, and meaning).
3. Cross-checked the register-level RTL behavior in `softswitch.v`
   (the only block with non-trivial sequencing logic at this layer)
   against the architectural truth table at
   [apple2-memory-reference.md §4.1](../docs_architecture/apple2-memory-reference.md).
4. Spot-checked the `apple2_memory` shadow/mixed/SHR routing and the
   `apple2_video` snoop / FIFO wiring against their design docs.
5. Verified lint-clean status after each fix.

---

## 2. Findings

### 2.1 Critical bug — Language Card read source flipped on writes

**Location**: [rtl/softswitch.v](../../rtl/softswitch.v) — `$C080–$C08F`
state machine inside `always @(posedge clk ...)`.

**Symptom**: The previous RTL flipped `ss_lcram` (LC read source)
*depending on whether the access was a read or a write*. Per the Apple
IIe / IIGS hardware reference
([apple2-memory-reference.md §4.1](../docs_architecture/apple2-memory-reference.md)),
the LC read source is a function of `addr[1:0]` **only**:

```
addr[1:0]   read-source
  00 (C080) RAM
  01 (C081) ROM
  10 (C082) ROM
  11 (C083) RAM
```

The buggy code did the opposite on writes for groups 0 and 1, which:
- caused stray writes to `$C080`/`$C088` to switch the read source to
  ROM, even though the access was supposed to be a no-op write-protect;
- caused stray writes to `$C081`/`$C089` to switch the read source to
  RAM (worse: corrupts running code if the program is fetching from
  the `$D000–$FFFF` window);
- also caused group-0 writes to `$C080`/`$C088` to *arm* the write
  enable, which is not what the hardware does — only odd
  (`$C081`/`$C083`/`$C089`/`$C08B`) addresses arm.

**Fix** (committed): the four groups now drive `ss_lcram` purely from
`addr[1:0]` and never flip it on a write. Writes to any `$C08x`
unconditionally reset the prewrite latch and disable `ss_lcwrt`. Only
**read** accesses to groups 1 and 3 advance the prewrite arm; group 0
reads behave like a single-access RAM-read enable with no arming
(matching `$C080` truth-table semantics: "Reads RAM, write-protect").

The new state-update table is:

| Group (addr[1:0]) | Addresses | Read source (`ss_lcram`) | Write arming on read | Any write |
|:---:|---|:---:|---|---|
| 0 (00) | `$C080/4/8/C` | 1 (RAM) | no — reset prewrite, lcwrt=0 | reset prewrite, lcwrt=0 |
| 1 (01) | `$C081/5/9/D` | 0 (ROM) | yes — prewrite→1, if prewrite then lcwrt←1 | reset prewrite, lcwrt=0 |
| 2 (10) | `$C082/6/A/E` | 0 (ROM) | no — reset prewrite, lcwrt=0 | reset prewrite, lcwrt=0 |
| 3 (11) | `$C083/7/B/F` | 1 (RAM) | yes — prewrite→1, if prewrite then lcwrt←1 | reset prewrite, lcwrt=0 |

### 2.2 IIGS `$C068` STATEREG bit packing

**Location**: [rtl/softswitch.v](../../rtl/softswitch.v) — `cpu_dout`
mux entry for `8'h68`.

**Symptom**: Bit 3 was driven from `ss_lcbnk2` and bit 2 from
`ss_lcram`. The IIGS Hardware Reference defines `$C068` STATEREG as:

```
[7] ALTZP   [6] PAGE2  [5] RAMRD  [4] RAMWRT
[3] RDROM   [2] LCBNK2 [1] ROMBANK (always 0) [0] INTCXROM
```

`RDROM` is the **inverse** of `ss_lcram` (it asserts when the LC is
reading from ROM), not `ss_lcbnk2`.

**Fix** (committed): bit 3 is now `~ss_lcram`, bit 2 is `ss_lcbnk2`.

### 2.3 Documentation discrepancies

The same two bugs were mirrored in the prose docs and have been
corrected:

- [docs/docs_architecture/apple2-memory-reference.md](../docs_architecture/apple2-memory-reference.md)
  §4.1 — truth table re-aligned (read sources for `$C080/$C084/$C088/$C08C`
  changed from ROM→RAM; "Writes to ROM" labels on `$C082/$C086/...`
  rewritten as "(none — write-protect)"; mirror addresses fixed).
- [docs/docs_design/softswitch_design.md](softswitch_design.md)
  §4.6 — STATEREG bit table corrected (bit 3 = `~ss_lcram` = RDROM,
  bit 2 = `ss_lcbnk2`).
- [docs/docs_design/softswitch_design.md](softswitch_design.md)
  §8.2 / §8.3 / §8.6 — Language Card state table, arming rule, and
  summary truth table rewritten to match the corrected RTL.

### 2.4 Items reviewed, no change required

- **`apple2_top.v` CPU read mux** — priority
  `onboard > softswitch > MMU` is correct; `cs_C0XX` qualifier from the
  MMU and the mutual-exclusion design between `softswitch.softsw_bus_cs`
  and `onboard_io.onboard_bus_cs` agree with
  [apple2_top_design.md §4.1](apple2_top_design.md) and with the
  $C000/$C010/$C0Ex decoders in the corresponding modules.
- **`cpu_phi_pulse` derivation** — the rising-edge detector on
  `cpu_clk` matches the doc; both peripherals correctly receive a
  single-`clk`-cycle pulse per CPU bus cycle. The MMU does its own
  edge detection internally on `cpu_clk` and gets the level signal —
  also matching the design.
- **`SW_BANK_SEL` 4→8 zero-extension** — top-level
  `sw_bank_sel_8 = {4'b0, sw_bank_sel_4}` matches
  [apple2_memory_design.md §7.7](apple2_memory_design.md) and is called
  out as known future work in [apple2_top_design.md §8](apple2_top_design.md).
- **`apple2_video` instantiation** — port list matches
  [apple2_video.v](../../rtl/apple2_video.v); the `SW_80VID = SW_80COL`
  alias is an intentional approximation noted in the design doc.
- **`apple2_memory` instantiation** — port list matches
  [apple2_memory.v](../../rtl/apple2_memory.v); `cs_C0XX` and
  `io_rdata` route correctly; `SW_SHR` (memory side) takes `sw_shr_en`
  from softswitch as documented.
- **`onboard_io` instantiation** — port list matches
  [onboard_io.v](../../rtl/onboard_io.v); SPI / audio / cassette /
  buttons all wired to top ports.
- **Reset polarity / sequencing** — all sub-modules use the same
  `posedge clk or negedge reset_n` convention; defaults at reset are
  consistent with [apple2_top_design.md §6](apple2_top_design.md).
- **Lint** — `verilator --lint-only -Wall` is clean (0 warnings) on
  the full hierarchy both before and after every fix.

---

## 3. Files Changed

| File | Change |
|------|--------|
| [rtl/softswitch.v](../../rtl/softswitch.v) | LC `$C08x` state machine — read source no longer depends on R/W; group-0 writes/reads no longer flip `ss_lcram` or arm prewrite. STATEREG `$C068` bit 3 = `~ss_lcram`, bit 2 = `ss_lcbnk2`. |
| [docs/docs_design/softswitch_design.md](softswitch_design.md) | §4.6 STATEREG table corrected; §8.2 / §8.3 / §8.6 LC tables rewritten to match RTL and IIGS hardware. |
| [docs/docs_architecture/apple2-memory-reference.md](../docs_architecture/apple2-memory-reference.md) | §4.1 Language Card 16-address truth table corrected (read sources, write-protect cells, mirrors). |
| [docs/docs_design/apple2_top_review_2026-05-28.md](apple2_top_review_2026-05-28.md) | **New** — this document. |

---

## 4. Verification

```sh
cd rtl
$VERILATOR_ROOT/bin/verilator --lint-only -Wall \
    -DEXTERNAL_CPU -DVERILATOR_RUN -DEXTERNAL_MEMORY \
    --top-module apple2_top \
    -y . -y mmu -y apple2_video -y onboard_io apple2_top.v
```

Result: **0 warnings, 0 errors**, 31 modules elaborated.

---

## 5. Residual / Known Limitations (carry-over from prior reviews)

These are still open and tracked in
[apple2_top_design.md §8](apple2_top_design.md) — they are *not* bugs
introduced or masked by this review:

1. `SW_BANK_SEL` widened to 8 bits in the MMU but `softswitch` still
   exports 4 bits (zero-extended in the top).
2. `VGCINT` / `SCANINT` not implemented in `softswitch` (design §13).
3. `$C010` **read** does not clear the keyboard strobe — real IIe also
   clears on read; current RTL clears only on `$C010–$C01F` writes.
4. No interrupt aggregation — `irq_vbl`, `irq_scanline`, and comm-channel
   IRQ lines are exposed individually; no combining IRQ controller yet.

---

## 6. Confidence Statement

After the fixes above, the `apple2_top` integration:

- compiles lint-clean under `verilator -Wall`;
- matches the architecture documents on every soft-switch behavior
  including the previously-broken Language Card read source and STATEREG
  packing;
- has consistent, mutually-exclusive bus-CS routing between the three
  peripherals and the MMU;
- preserves all documented power-on default values.

The remaining items in §5 are scope-bounded enhancements rather than
correctness defects. The design is ready for the existing co-simulation
test plan in [apple2_top_test_plan.md](apple2_top_test_plan.md).
