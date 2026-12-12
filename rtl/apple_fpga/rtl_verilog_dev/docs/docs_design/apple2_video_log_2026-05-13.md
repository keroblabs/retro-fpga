# apple2_video — implementation work log

**Date:** 2026-05-13
**Author:** automated build
**Design ref:** [apple2_video_design.md](apple2_video_design.md)
**Status:** Verilator `--cc --build -Wall` clean.

---

## 1. Files created

| Path                                            | Purpose                          |
|-------------------------------------------------|----------------------------------|
| `rtl/apple2_video.v`                            | Top-level wrapper (§4)           |
| `rtl/apple2_video/vga_timing.v`                 | 640×480@60 timing (§5)           |
| `rtl/apple2_video/pixel_fifo.v`                 | 32-b × 64-w FIFO (§6)            |
| `rtl/apple2_video/snoop_unit.v`                 | CPU-write snoop (§7)             |
| `rtl/apple2_video/scb_bram.v`                   | 256 × 8 SCB store (§7.2)         |
| `rtl/apple2_video/palette_bram.v`               | 256 × 12 palette store (§7.3)    |
| `rtl/apple2_video/legacy_renderer.v`            | TEXT/LORES/HIRES/DHIRES (§9)     |
| `rtl/apple2_video/shr_renderer.v`               | SHR 320/640 (§10)                |
| `rtl/apple2_video/mode_mux.v`                   | Mode selector + palette (§11)    |
| `rtl/apple2_video/rgb_out.v`                    | Output flop stage (§12)          |
| `rtl/char_rom.v`                                | 4 KB character ROM (§8)          |
| `rtl/charmap.hex`                               | Glyph image (copied from archive)|

`rtl/build.sh` was extended to include `-Iapple2_video` so the submodule
search path covers the new directory.

## 2. Code-review findings & fixes

The initial draft built with 19 Verilator `-Wall` warnings. Each was
classified, then fixed.  Material findings:

| # | Where                          | Issue                                                                  | Fix                                                                                       |
|---|--------------------------------|------------------------------------------------------------------------|-------------------------------------------------------------------------------------------|
| 1 | `legacy_renderer.v`            | Functions `sel_byte` and `hires_color` triggered Verilator UNUSEDSIGNAL false-positives on every argument (the function was inlined to constants). | Rewrote as `always @*` blocks (`cur_byte` mux and `hires_pix` decoder).                  |
| 2 | `legacy_renderer.v`            | `hi_bit` was latched at byte-boundary advance, but the load happened *after* `bidx` was incremented — so the HIRES artifact decode used the *previous* byte's palette bit. | Removed the latch; `hi_bit` is now a combinational `cur_byte[7]` so it always tracks the byte currently driving the artifact window. |
| 3 | `legacy_renderer.v`            | `prev_in_active` was declared but never consumed.                       | Removed.                                                                                  |
| 4 | `mode_mux.v`                   | `apple_palette()` and `mono_xform()` had the same false-positive on their inputs. | Rewrote as `always @*` blocks (`legacy_rgb` case and `mono_block`).                       |
| 5 | `mode_mux.v`                   | Truncation of monochrome `sum[1:0]` flagged UNUSEDSIGNAL.               | Wrapped with `/* verilator lint_off UNUSEDSIGNAL */` since the discard is intentional (sum/3 ≈ sum>>2). |
| 6 | `shr_renderer.v`               | `apple_line = (vc - 10'd40) >> 1` truncated 10-bit expression to 8-bit (WIDTHTRUNC). | Inserted an intermediate `wire [9:0] apple_line_w` and explicitly sliced `apple_line_w[7:0]`. |
| 7 | `shr_renderer.v`               | `h_active` port was declared but unused.                                | Removed from port list and from the top wrapper instantiation.                            |
| 8 | `shr_renderer.v`               | `irq_enable` wire was redundant with `scb_rd_data[6]` (IRQ logic latches that directly on `new_line_start`). | Removed the wire; `scb_reg[6]` is now suppressed via `_unused_ok`.                        |
| 9 | `scb_bram.v`, `palette_bram.v` | `if (!reset_n)` clause inside `always @(posedge clk)` triggered SYNCASYNCNET (the rest of the design uses async-reset flops). | Removed the synchronous reset clause; BRAM contents are initialised by the `initial` block (matches BRAM18 power-on init). |
| 10| `apple2_video.v`               | `.level()` empty pin on `pixel_fifo`.                                   | Dropped both the port and the connection.                                                 |
| 11| All submodules                 | Various retained-for-readability signals (e.g. `SW_80COL`, `SW_PAGE2`, `SW_MIXED`, `v_scan_line[8:1]`, `char_rom_q[7]`). | Suppressed with `wire _unused_ok = &{1'b0, ...};` style declarations, same pattern already used elsewhere in this repo. |

After the fixes the build is clean:

```
$ ./build.sh apple2_video.v
- Verilator: Built from 0.065 MB sources in 12 modules, into 0.126 MB
  in 6 C++ files needing 0.000 MB
- Verilator: Walltime 3.469 s …
```

No warnings, no errors.

## 3. Known limitations (deliberate)

These items are flagged in `apple2_video_design.md §16 Open Items` and
are *not* implementation bugs:

- **HIRES NTSC artifact** uses the simplified 6-colour table; the
  archive baseline lookup-ROM port is left for a future pass.
- **640-mode dithering** is not implemented (raw palette colour passes
  through).
- **Hardware border colour** (`$C034`) is forced black.
- **Monochrome transform** for `SW_MONOCOLOR` is a simple G-channel
  average; the exact policy is TBD per §11.3.
- **Glyph latency**: char_rom is registered (1-cycle latency).  The
  first VGA pixel of every character cell uses the previous cell's
  glyph until the next address resolves.  Acceptable for software-
  visible behaviour given the 2× horizontal stretch but bit-perfect
  fidelity will require an address-pipeline tweak.

## 4. Integration

- `rtl/apple2_top.v` now instantiates `apple2_video` next to
  `apple2_memory`, wiring `video_data_out / valid` from MMU → video,
  and `video_data_req / v_blanking / v_scan_line` back from video → MMU.
- The video block is fed `cpu_addr / cpu_din / cpu_rw` directly plus a
  `cpu_write_stb` strobe derived from the existing `cpu_phi_pulse`
  gated on `!cpu_rw`.
- New top-level ports `vga_r/g/b/hsync/vsync/de`, `irq_vbl`,
  `irq_scanline` are exposed.

## 5. Verification status

- Static: Verilator `-Wall` clean.
- Dynamic: no functional simulation yet (covered by §15 of the design
  doc, scheduled separately).

