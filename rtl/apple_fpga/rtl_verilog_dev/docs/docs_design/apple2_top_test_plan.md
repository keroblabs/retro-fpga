# Apple II / IIGS Top-Level — Verification Test Plan

**Date**: 12 May 2026
**Target**: `apple2_top` ([rtl/apple2_top.v](../../rtl/apple2_top.v))
**Status**: Draft — pre-simulation
**Related**: [apple2_top_design.md](apple2_top_design.md),
[apple2_video_design.md](apple2_video_design.md)

---

## 1. Goals

1. Confirm that the integrated design passes static checks
   (`verilator --lint-only -Wall`) and elaborates cleanly under
   Icarus / Verilator simulators.
2. Verify each sub-module's behavior is preserved through the wrapper.
3. Verify the inter-module wiring: soft-switch effects observable in
   memory accesses; CPU read mux returns the correct source on every
   `$C0xx` access; `cs_C0XX` correctly qualifies both peripherals.
4. Verify the CPU-phi pulse correctly gates one-bus-cycle state changes
   in the peripherals.
5. Verify boot-time defaults: `SW_BOOTROM=1`, `SW_TEXT=1`,
   `SW_LCBNK2=1`, all others off.

---

## 2. Test Environment

### 2.1 Tool chain

| Tool      | Version       | Purpose                          |
|-----------|---------------|----------------------------------|
| Verilator | 5.045         | Lint + cycle-accurate simulation |
| Icarus    | 12.x          | Reference simulation             |
| GTKWave   | (any)         | Waveform inspection              |

### 2.2 Testbench wrapper

A new `tb_apple2_top.v` (under `sim/`) instantiates `apple2_top` plus:

- A behavioral CPU driver that emits bus cycles per a script
  (`addr`, `din`, `rw`, hold for one `cpu_clk` period).
- A behavioral SDRAM model returning canned read data with configurable
  latency.
- A behavioral SPI master driving 16-bit frames into `spi_*`.
- A VGA capture sink that records `vga_r/g/b/hsync/vsync/de` to a frame
  buffer + PNG for golden-image comparison (replaces the previous
  "video FIFO stub" — the FIFO now lives inside `apple2_video`).

---

## 3. Test Cases

Numbering: `TC-<group>-<id>`. Each case lists *Setup → Stimulus → Expected*.

### 3.1 Reset and power-on (TC-RST)

| ID        | Description                                                  |
|-----------|--------------------------------------------------------------|
| TC-RST-01 | Assert `reset_n=0` for ≥ 4 cycles; deassert. Verify `SW_BOOTROM=1`, `SW_TEXT=1`, `SW_LCBNK2=1`, `SW_AN0..2=1`, `SW_TBCOLOR=8'hF0`, all other `SW_*=0`. |
| TC-RST-02 | After reset, verify CPU read of `$F00000` returns boot ROM byte 0 (matches `rtl/bootrom.hex` first byte). |
| TC-RST-03 | Re-assert reset during an in-flight SDRAM read; verify clean recovery (no x-propagation, `mem_ready` returns high). |

### 3.2 Soft-switch end-to-end (TC-SS)

For every entry in [softswitch_design.md §15.1–15.4]:

| ID       | Description                                                  |
|----------|--------------------------------------------------------------|
| TC-SS-01 | Strobe each `$C000`–`$C00F` switch (write to ON, write to OFF). Verify `SW_*` toggles. Read each status `$C011`–`$C01F`; verify bit 7. |
| TC-SS-02 | Strobe each `$C050`–`$C05F` switch. Verify `SW_*` toggles. AN3/DHIRES inversion: `$C05E` → `SW_DHIRES=1`, `$C05F` → `SW_DHIRES=0`. |
| TC-SS-03 | Write `$80` to `$C021` → `SW_MONOCOLOR=1`; read back; write `$00` → 0. |
| TC-SS-04 | Write `$9C` to `$C022` → `SW_TBCOLOR=8'h9C`; read back exact byte. |
| TC-SS-05 | Write `$A1` to `$C029` → `SW_SHR_EN=1`, `SW_SHR_MONO=0`. Write `$20` → `SW_SHR_EN=0`, `SW_SHR_MONO=1`. Read back the full byte; verify reserved bits preserved (RMW). |
| TC-SS-06 | Write `$7F` to `$C035` → `SW_SHADOW=7'h7F`. Read returns `{1'b0, 7'h7F}`. |
| TC-SS-07 | Write `$80`/`$00` to `$C036` → `SW_CPU_SPEED` toggles. |
| TC-SS-08 | Write `$80`/`$00` to `$C04E`/`$C04F` → `SW_ROMWRT`/`SW_BOOTROM` toggle. |
| TC-SS-09 | Toggle `v_blanking`; verify `$C019` read returns `~v_blanking` in bit 7. |
| TC-SS-10 | Sequence 80STORE+PAGE2+RAMRD+RAMWRT+LCBNK2+LCRAM+INTCXROM; read `$C068` and verify packed byte matches §4.6. |
| TC-SS-11 | Write `$0F` to `$C073` → `SW_BANK_SEL[3:0]=4'hF`; read back returns `8'h0F` (high nibble 0). |

### 3.3 Language Card state machine (TC-LC)

| ID       | Description                                                  |
|----------|--------------------------------------------------------------|
| TC-LC-01 | Read `$C080` → `SW_LCRAM=1`, `SW_LCBNK2=1`, `SW_LCWRT=0`, `SW_LC_PREWRITE=1`. Read again → `SW_LCWRT=1`. |
| TC-LC-02 | After TC-LC-01, write `$C080` → `SW_LCRAM=0`, `SW_LCWRT=0`, `SW_LC_PREWRITE=0`. |
| TC-LC-03 | Read `$C081` once → `SW_LCRAM=0`, `SW_LC_PREWRITE=1`. Read again → `SW_LCWRT=1`. |
| TC-LC-04 | Read `$C082` → all flags reset (Group 2 wipes the arm). |
| TC-LC-05 | Bank: read `$C088` → `SW_LCBNK2=0`. Read `$C080` → `SW_LCBNK2=1`. |
| TC-LC-06 | Mirror: confirm `$C084`–`$C087` behave identically to `$C080`–`$C083`. |
| TC-LC-07 | Cross-group arm: read `$C081` then `$C083` → `SW_LCWRT=1`. |

### 3.4 Onboard I/O — keyboard (TC-KBD)

| ID        | Description                                                  |
|-----------|--------------------------------------------------------------|
| TC-KBD-01 | SPI master sends frame addr=`0x00`, data=`$41`. Verify `kbd_strobe=1` and CPU read of `$C000` returns `$C1` (bit 7 set + `$41`). |
| TC-KBD-02 | After TC-KBD-01, CPU writes `$C010`. Verify `kbd_strobe=0`; CPU read of `$C010` returns `$00`. |
| TC-KBD-03 | Read `$C000` returns `{kbd_strobe, kbd_data}` (does NOT clear strobe — design limitation). |
| TC-KBD-04 | Collision: same-cycle SPI write addr=`0x00`,data=`$42` and CPU write `$C010` → verify `kbd_strobe=1`, `kbd_data=$42` (SPI wins per fix). |
| TC-KBD-05 | Mirrored clear: write `$C015` → `kbd_strobe=0` (any $C01x write clears). Verify `softsw_bus_cs` still asserts on $C015 reads but $C015 write triggers strobe clear. |

### 3.5 Onboard I/O — paddles / buttons (TC-PDL)

| ID        | Description                                                  |
|-----------|--------------------------------------------------------------|
| TC-PDL-01 | SPI loads `pdl_load_val[0..3]` = (10, 5, 1, 0). CPU writes `$C070`. Verify `$C064..C067` bit 7 high for 11/6/2/1 `cpu_phi_pulse` cycles respectively, then go low. |
| TC-PDL-02 | CPU **reads** `$C070` — triggers all four counters (any-access trigger per design §6.4). Verify equivalence with TC-PDL-01. |
| TC-PDL-03 | Button override: SPI write addr=`0x06`,data=`3'b101`. Drive `btn0=0,btn1=0,btn2=0` → reads of `$C061`/`$C062`/`$C063` bit 7 = 1/0/1 (OR override). |
| TC-PDL-04 | `cassette_in` toggles → `$C060` bit 7 follows. |

### 3.6 Onboard I/O — speaker / cassette toggle (TC-AUD)

| ID        | Description                                                  |
|-----------|--------------------------------------------------------------|
| TC-AUD-01 | CPU reads `$C030` 1000 times. Verify `speaker_out` toggles exactly 1000 times. |
| TC-AUD-02 | CPU writes `$C020`. Verify `cassette_out` toggles regardless of `cpu_din`. |
| TC-AUD-03 | Toggle does not fire when `cpu_phi_pulse=0`. |

### 3.7 Onboard I/O — comm channels (TC-COMM)

| ID         | Description                                                  |
|------------|--------------------------------------------------------------|
| TC-COMM-01 | CPU writes `$55` to `$C096` → `comm_tx_pending[0]=1`. SPI sends frame addr=`0x07` → next SPI frame MISO MSB byte is `$55`; `comm_tx_pending[0]=0`. |
| TC-COMM-02 | SPI sends frame addr=`0x08`,data=`$AA` → `comm_rx_full[0]=1`, `comm_rx_data[0]=$AA`. CPU reads `$C096` → returns `$AA`; `comm_rx_full[0]=0`. |
| TC-COMM-03 | TX collision (CPU set + SPI clear same cycle): CPU wins (`comm_tx_pending[ch]=1` and new data stored). |
| TC-COMM-04 | RX collision (SPI set + CPU clear same cycle): SPI wins (`comm_rx_full[ch]=1`, new data stored). |
| TC-COMM-05 | Status read `$C0x7` returns `{tx_full[ch], rx_full[ch], 1'b0, tx_overflow[ch], 4'b0}`. |
| TC-COMM-06 | Aggregated status: set various flags, send SPI default-readback frame → MISO returns `{5'b0, kbd_strobe, 2'b0, comm_agg_status}`. |
| TC-COMM-07 | Partial SPI frame (< 16 bits) is silently discarded — no state change. |
| TC-COMM-08 | TX backpressure: with `tx_pending[0]==1`, CPU writes `$AA` to `$C096` → the write is dropped (`comm_tx_data[0]` unchanged) and `comm_tx_overflow[0]==1`. CPU read of `$C097` returns bit 5 = 1 and clears the overflow flag. |

### 3.7a Onboard I/O — Disk II (slot 6) (TC-DSK)

| ID        | Description                                                  |
|-----------|--------------------------------------------------------------|
| TC-DSK-01 | Cold reset: SPI reads `0x10` → `{cpu_tx_pending=0, cpu_rx_consumed=1, write_mode=0, drive_sel=0, motor_on=0, curr_track=6'd0}`. |
| TC-DSK-02 | Stepper outward: CPU issues the canonical phase pulse sequence (`$C0E1`, `$C0E3`, `$C0E2`, `$C0E5`, `$C0E4`, ...) for 35 tracks. Verify `0x10[5:0]` advances 0→34 and saturates at 34 (do not pass 79 half-track limit). |
| TC-DSK-03 | Stepper inward: from track 34, walk back to track 0; verify saturation at 0 (no underflow). |
| TC-DSK-04 | Motor on/off (`$C0E9`/`$C0E8`) reflected in `0x10[6]`. |
| TC-DSK-05 | Drive select (`$C0EA`/`$C0EB`) reflected in `0x10[7]`. |
| TC-DSK-06 | Mode select (`$C0EE`/`$C0EF`) reflected in `0x10[8]`. |
| TC-DSK-07 | Read path: SPI writes `0x11` data=`$D5` → CPU read `$C0EC` returns `$D5`; `0x10[9]` toggles 0→1 after the CPU read. |
| TC-DSK-08 | Write path: enter write mode (`LDA $C0EF`), `STA $C0ED` with `$D5`, `LDA $C0EC` — verify `0x10[10]==1` and SPI read of `0x11` returns `$D5` and clears the pending bit. |
| TC-DSK-09 | Collision: CPU reads `$C0EC` in the same `cpu_phi` cycle as SPI writes `0x11` — verify SPI write wins (new data present, `cpu_rx_consumed==0`). |
| TC-DSK-10 | `disk_bus_cs` mutually exclusive with `softsw_bus_cs` and other onboard sub-decoders over the full `$C0E0–$C0EF` range. |

### 3.8 CPU read-data mux mutual exclusion (TC-MUX)

| ID       | Description                                                  |
|----------|--------------------------------------------------------------|
| TC-MUX-01 | For every `$C0xx` byte, perform a read. Record `onboard_bus_cs` and `softsw_bus_cs`. Assert AT MOST ONE is high on every read. |
| TC-MUX-02 | Confirm `$C019` read returns `~v_blanking` (softswitch wins). |
| TC-MUX-03 | Confirm `$C000` read returns keyboard byte (onboard wins). |
| TC-MUX-04 | Confirm undecoded `$C040` read returns `$00`. |
| TC-MUX-05 | Confirm `$C001` write strobes 80STORE on (softswitch) AND `onboard_bus_cs=0`. |

### 3.9 MMU integration (TC-MMU)

| ID        | Description                                                  |
|-----------|--------------------------------------------------------------|
| TC-MMU-01 | Set `80STORE=1`, `PAGE2=1`; CPU writes `$0400`. Verify SDRAM write address routes to aux bank (bit 16 set per shuffle). |
| TC-MMU-02 | Set `RAMRD=1`; CPU reads `$0800`. Verify cache miss issues SDRAM read on aux side. |
| TC-MMU-03 | Two reads of `$C083` then write to `$D000`. Verify SDRAM write to LC Bank 2 ($D000..$DFFF in aux). |
| TC-MMU-04 | Write `$80` to `$C029` → `SW_SHR_EN=1`. Verify next video fetch uses SHR sequencer addresses (`$01_xxxx` or `$E1_xxxx`), shuffle bypassed. |
| TC-MMU-05 | `SW_BOOTROM=1`; CPU read of `$FFFC` returns boot ROM byte. After CPU writes `$C04F=$00`, read of `$FFFC` returns SDRAM byte. |
| TC-MMU-06 | `cs_C0XX` is asserted for any `$00_C0xx` access and only those. |

### 3.9a Bus arbiter — writes and telemetry (TC-BUS)

| ID        | Description                                                  |
|-----------|--------------------------------------------------------------|
| TC-BUS-01 | CPU write to SDRAM: hold `mem_done` low for 20 `clk` after `mem_wr` pulses; verify `mem_ready` stays low across those cycles and re-asserts on the `mem_done` pulse. |
| TC-BUS-02 | CPU read miss then immediate CPU write (back-to-back CPU slots): verify only one CPU-side transaction is in flight at any time (arbiter gates the second slot start on `!cpu_rd_inflight && !cpu_wr_inflight`). |
| TC-BUS-03 | `bus_slack_cycles`: with `cpu_clk` period = 98 `clk` and no video fetches, verify `bus_slack_cycles ≥ 90` on the sample after a fully idle period; after a CPU cache-miss + video fetch in the same period, verify slack drops accordingly. |
| TC-BUS-04 | `bus_slack_cycles` saturation: hold `cpu_clk` low for > 300 `clk` while forcing `dma_idle`; verify the counter saturates at `8'hFF`. |
| TC-BUS-05 | `bus_overrun` set: force `cpu_clk` fast enough that a CPU slot starts while `cpu_rd_inflight` is still 1 and `cpu_rd_req` is asserted; verify `bus_overrun` latches high. |
| TC-BUS-06 | `bus_overrun_clr` semantics: after TC-BUS-05, pulse `bus_overrun_clr` for one cycle; verify `bus_overrun` returns to 0. Then repeat the overrun condition and verify it re-latches. |
| TC-BUS-07 | Coincident set + clear: apply `bus_overrun_clr` in the same `clk` where the set condition fires; verify `bus_overrun` remains high (set wins, sticky-error semantics). |

### 3.10 Timing / phi-pulse (TC-PHI)

| ID        | Description                                                  |
|-----------|--------------------------------------------------------------|
| TC-PHI-01 | Drive `cpu_clk` high for 8 consecutive `clk` cycles. Verify `cpu_phi_pulse` is high for exactly one of those cycles. |
| TC-PHI-02 | Issue strobe to `$C001` (SET80COL) with `cpu_clk` held high for 8 cycles. Verify `SW_80STORE` rises exactly once (no double-strobe). |
| TC-PHI-03 | Issue a paddle trigger (`$C070` write); verify paddle counters decrement exactly once per `cpu_clk` rising edge, not per `clk` edge. |

### 3.11 Integration / boot stimulus (TC-BOOT)

| ID         | Description                                                  |
|------------|--------------------------------------------------------------|
| TC-BOOT-01 | Run reset → 10000 CPU cycles with the actual `bootrom.hex` content + a behavioral 6502 / 65816 model. Verify the boot ROM completes its sign-on without entering undefined opcode. |
| TC-BOOT-02 | During TC-BOOT-01, capture the SDRAM write trace and verify no writes outside the expected $0000..$BFFF, $C300, $D000..$FFFF ranges (LC arming required to write the LC range). |
| TC-BOOT-03 | Inject a keypress via SPI mid-boot. Verify firmware sees the key code on `$C000` and clears the strobe via `$C010`. |

### 3.12 SPI protocol (TC-SPI)

| ID        | Description                                                  |
|-----------|--------------------------------------------------------------|
| TC-SPI-01 | SPI clock rate at `clk/4`: send 100 random frames; verify no metastability and all frames latch correctly. |
| TC-SPI-02 | SPI clock rate at `clk/8`: same as above. |
| TC-SPI-03 | Drive SPI CS active with no clock edges; deassert CS — verify no frame latched (`spi_bit_cnt=0`). |
| TC-SPI-04 | Drive 17 SCK pulses then deassert — frame must be discarded (count != 16). |
| TC-SPI-05 | Default MISO readback: after a non-data-read frame, the next frame's MISO returns `{5'b0, kbd_strobe, 2'b0, comm_agg_status}`. |

### 3.13 Video integration (TC-VID)

These tests target the `apple2_video` block as instantiated inside
`apple2_top`. They complement the standalone video tests in
[apple2_video_design.md §15](apple2_video_design.md).

| ID         | Description                                                  |
|------------|--------------------------------------------------------------|
| TC-VID-01  | After reset, sample `vga_hsync` and `vga_vsync` over one full frame (525 lines × 800 px). Verify timing matches 640×480@60 CVT (HSYNC active-low for 96 px starting at hc=656; VSYNC active-low for 2 lines starting at vc=490). |
| TC-VID-02  | Verify `v_blanking` rises at vc=440 (top of bottom border) and falls at vc=40 of the next frame. Verify `v_scan_line` increments 0..524 in lock-step with the VGA line counter. |
| TC-VID-03  | `irq_vbl` pulses for exactly one `clk` cycle when vc transitions from 479 to 480. |
| TC-VID-04  | Default text mode (post-reset): preload SDRAM with a known TEXT page (40×24 "HELLO" pattern at $0400). Run for one frame; capture VGA; verify the rendered pixels match the golden PNG. |
| TC-VID-05  | TEXT80: write `$C00D` (SET80VID); preload an 80-column page across MAIN+AUX; capture a frame; compare against golden. |
| TC-VID-06  | LORES: clear TEXT (`$C051`), set $0400..$0427 to alternating $07/$F0 (light-blue / black blocks). Verify top half of row 0 has the expected colour, bottom half the other. |
| TC-VID-07  | HIRES: clear TEXT, set HIRES (`$C057`), draw a row of single-pixel streaks at $2000. Verify NTSC artifact column-parity colouring (Purple/Green/Blue/Orange). |
| TC-VID-08  | DHIRES: set 80VID+HIRES+AN3 (`$C00D`/`$C057`/`$C05E`); fill MAIN/AUX so each byte = $0F, $00, $0F, ... ; verify the 4-bit sliding window emits the alternating-nibble palette colour. |
| TC-VID-09  | MIXED: enable MIXED via `$C053`. Verify the bottom 4 character rows (VGA lines 360–439) render TEXT regardless of the graphics-mode setting. |
| TC-VID-10  | SHR enable: write `$80` to `$C029`. Verify `apple2_memory` switches to SHR sequencer (cf. memory §8.5), pixel FIFO drains within one Apple line, and `apple2_video` begins palette-lookup output. |
| TC-VID-11  | Snoop unit — SCB: CPU writes $E1_9D00 = $80 (res_640 bit set for Apple line 0). Read back via debug hook; confirm `scb_bram[0]=$80`. Repeat from bank $01 to validate SHADOW path. |
| TC-VID-12  | Snoop unit — palette: CPU writes $E1_9E00=$0A then $E1_9E01=$BC. Verify palette entry 0,0 becomes `{R=$A, G=$B, B=$C}` (RGB444 0x ABC). Repeat from bank $01. |
| TC-VID-13  | Color-Fill (320 mode): preload SCB with color_fill=1 and a palette where entry 0 = black; preload pixel data $05 $00 $00. Verify first pixel = palette[0,5], next zeros emit palette[0,5] (carried colour). |
| TC-VID-14  | Scan-line IRQ: program SCB[100].6=1; verify `irq_scanline` pulses once per frame at the start of VGA line 240 (= 40 border + 100×2 = 240). |
| TC-VID-15  | VBL IRQ delivery: confirm `irq_vbl` rate is exactly 60 Hz over a 1 s simulated window. |
| TC-VID-16  | Mode switch: toggle SW_SHR_EN mid-frame; verify the pixel FIFO is flushed (`fifo_reset` pulse) and the renderer does not emit garbage from stale data. |
| TC-VID-17  | Border / Apple-line 192–199: in legacy modes, verify VGA lines corresponding to Apple lines 192–199 emit black (memory controller suppresses fetch, video falls back to black). |
| TC-VID-18  | Mono override: write `$C021=$80`; verify all RGB output is green-only (R=B=0) and brightness tracks the un-mono luma. |
| TC-VID-19  | FIFO under-run: artificially stall `mem_done` for 100 cycles mid-line; verify the renderer freezes the current pixel and resumes cleanly when data returns; no permanent mis-alignment. |
| TC-VID-20  | Character ROM read-back: at reset, drive char_rom_addr through all 4096 entries via a debug hook and compare against `rtl/charmap.hex`. |

---

## 4. Coverage Targets

| Coverage item                                     | Target |
|---------------------------------------------------|--------|
| All `$C0xx` reads (256 unique addresses)          | 100%   |
| All `$C0xx` writes (256 unique addresses)         | 100%   |
| All SPI addresses 0x00–0x11                       | 100%   |
| Reserved SPI addresses 0x12–0x1F (no-op)          | ≥ 1 each |
| LC state-machine groups × R/W × bank (16 cases)   | 100%   |
| Paddle counter at 0, 1, 2, max (2047), midpoint   | 100%   |
| Paddle trigger via both read and write of $C070   | 100%   |
| Comm channel collision (TX, RX) on each of 4 channels | 100% |
| Comm channel TX backpressure / overflow per channel   | 100% |
| Disk II stepper full range (track 0→34→0)         | 100%   |
| Disk II R/W path with SPI master providing nibbles | 100%  |
| Reset during active SPI / SDRAM access            | 100%   |
| All `SW_*` outputs observed at both polarities    | 100%   |
| All five legacy video modes (TEXT40/80, LORES, HIRES, DHIRES) | 100% |
| SHR 320 / 640 modes, Color-Fill, scan-line IRQ    | 100%   |
| Snoop unit hit per bank ($E1 + $01) × region (SCB + palette) | 100% |
| VGA timing assertions (hsync, vsync, de) per CVT  | 100%   |

---

## 5. Pass / Fail Criteria

A test case **passes** when all of:

1. No simulator-reported `x` or `z` on any `SW_*`, `cpu_dout`, or
   `mem_*` signal after reset deassertion.
2. The expected register / output value is observed within the cycle
   budget documented for the case.
3. No assertion failures in the testbench (collision and mux-exclusion
   assertions remain green).

The suite **passes** when every test case passes and the coverage
targets in §4 are met.

---

## 6. Static Checks (Already Passing)

- `verilator --lint-only -Wall --top-module apple2_top -y rtl -y rtl/mmu -y rtl/apple2_video -y rtl/onboard_io <files>` → 0 warnings, 0 errors.

These checks must remain green for every patch landing in `rtl/`.

---

## 7. Open Items

1. **CPU model**: behavioral 6502 or 65816 model not in tree. Imported
   from open-source (`m65c02` or similar) when full boot-trace tests
   (TC-BOOT-*) are run.
2. **SDRAM model**: a simple 1-cycle latency model is sufficient for
   functional testing; real SDRAM timing belongs to the PHY-level
   testbench (out of scope here).
3. **Coverage tooling**: Verilator `--coverage-toggle --coverage-line`
   to confirm 100% line/toggle coverage on `apple2_top.v`,
   `softswitch.v`, `onboard_io.v` and every sub-module under
   `rtl/onboard_io/`. Build is driven exclusively via `./rtl/build.sh`;
   testbenches link against `rtl/obj_dir/libVapple2_top.a` using the
   generated `Vapple2_top.mk` fragment. Per-sub-module unit testbenches
   (onboard_io design §15.5 Phase D) are to be defined at a later stage.
4. **Co-simulation harness**: end-to-end interactive regressions
   (DOS 3.3 boot, ProDOS boot, Applesoft demos) run through the
   harness described in [apple2_cosim_strategy.md](apple2_cosim_strategy.md);
   they complement but do not replace the cases in §3. The harness
   design (`cosim_main` and related files) is deferred until all RTL
   development material is reviewed.
