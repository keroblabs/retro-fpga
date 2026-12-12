# Sharp LM64183P LCD controller (initial RTL)

Standalone Verilog-2001 implementation targeting a Cyclone IV at 50 MHz.
This is **not yet integrated** into the Apple IIGS VGA memory controller
or any FPGA pin assignments. It does not implement the IIGS SHR renderer.

## File map

- `lcd_controller.v`: top-level wiring and panel data gating.
- `lcd_clock_gen.v`: shared 50 MHz / 48 and / 16 timing enables.
- `lcd_scan_timing.v`: CP1/S, 160 x 240 dual-scan counts and border masks.
- `lcd_fetch_scheduler.v`: alternating panel fetch requests, one-line-ahead
  prefetch and demand-driven upper/lower arbitration.
- `lcd_pixel_unpack.v`: MAIN/AUX format and 280->560 doubling.
- `lcd_pair_buffer.v`: per-panel two-bank 56-bit pixel staging/shift.

## Clocks and layout

- 50 MHz clock. External `cpu_clk` = 1.041666667 MHz (period 960 ns).
- External `lcd_cp2` = 3.125 MHz (period 320 ns). Three CP2 pulses
  occur for each CPU period. A pulse transfers four upper and four lower
  pixels, or 24 physical pixels per CPU period in total.
- 160 four-pixel columns x 240 paired rows yields 81.3802083 Hz.
  **No additional CP2 blanking pulses** are included.
- Scan row 0..239 drives upper physical row `scan_row` and lower
  physical row `scan_row+240` at the same time.
- Columns 0..9 and 150..159 are black (40 physical pixels per side),
  as are the upper/lower inactive lines. The BORDER_ON parameter can
  select white blanking instead; LM64183P logic high = black dot.
- Physical lines 48..431 are active. Every Apple line is displayed twice:
  upper Apple line = `(scan_row-48)/2` for scan rows 48..239;
  lower Apple line = `(scan_row+192)/2` for scan rows 0..191.
- Data remains valid for 80 ns after each CP2 falling edge before the
  serializer advances its pixel group, exceeding Sharp's 40 ns hold limit.
- CP1 high lasts 160 ns between the last CP2 falling edge of one
  row and the first CP2 rising edge of the next row. The pulse is
  latched at its falling edge. S is high around the frame-start CP1 fall.
- The first frame immediately after reset may have missing pixels while
  the initial lower-half fetch pipeline fills; inactive-half transitions
  flush any residual buffers.

## Memory interface / caller obligation

A request is driven just after the falling edge of `cpu_clk`, for
half a CPU period (~480 ns) until the next rising edge. When `fetch_req`
is high, the memory controller **must** place the requested 32-bit word
on `video_data` in time for the following rising edge. No ready/valid
or wait states are implemented; there is no physical memory interface.

Request outputs:

- `fetch_lower = 0`: upper display half; `1`: lower half.
- `fetch_apple_line`: Apple source line 0..191.
- `fetch_word`: next sequential 28-pixel group, 0..19 per line.

The memory controller must handle Apple II text/lores/hires addressing,
character generation, page and bank switching, and the proposed address
bit swap. This controller requires **already rendered 1-bit pixels**
encoded in the following four 7-bit fields:

```text
31     ignored
30:24  MAIN + 1 (7 pixels, left-to-right from bit 24)
23     ignored
22:16  AUX  + 1 (7 pixels, left-to-right from bit 16)
15     ignored
14:8   MAIN     (7 pixels, left-to-right from bit 8)
7      ignored
6:0    AUX      (7 pixels, left-to-right from bit 0)
```

With `wide_mode=1`, pixel order is AUX, MAIN, AUX+1, MAIN+1
(28 source pixels / read). With `wide_mode=0`, each of the
14 MAIN/MAIN+1 pixels is duplicated **individually**, yielding
28 physical pixels. Keep `wide_mode` stable over a fetch and,
preferably, over a full source line.

The 28-pixel words are written in order, two per 56-bit bank. Each
panel half has two such banks; one drains as 14 consecutive 4-bit
LCD transfers while the other is filled. Data bit 0 is the leftmost
pixel; the physical first pixel is connected to DU3/DL3 (not DU0/DL0).

Six memory reads in seven CPU cycles is the average bandwidth required
when both halves continuously display pixels. It must **not** be an
unconditional every-seventh-cycle stall: such a stall may coincide with
a critical double-buffer refill. The scheduler is work-conserving:
it issues a read whenever a bank has room and a row needs data, and
idles naturally when buffers are full or the panel is blank.
The scheduler checks bank space before each request and supports
prefetching the next line. It does not stall or retry a late memory
response. Underflow flags are sticky and can also indicate first-frame
startup underflow; reset is required to clear them.

## Hardware integration warnings

- The LM64183P is a **5 V logic panel** with 0.8 x VDD minimum
  input-high threshold in its original specification. Cyclone IV
  3.3 V outputs must not be assumed directly compatible; use
  appropriate level translation and check electrical limits.
- The panel also needs its separate **DISP**, **VDD**, negative
  **VEE** LCD-bias, and CCFT/backlight hardware. This module does
  not control power-up/down sequencing or those connections.
- Slow-mode CPU timing here is approximately 1.85% faster than the
  authentic Apple IIe 14.31818 MHz / 14 clock, and is not a drop-in
  replacement for the existing Apple IIGS CPU clock policy.
- Recheck CP1/S edge timing and all data setup/hold times on hardware,
  with suitable buffering for the large panel input capacitance.

Design timing source: original Sharp LM64183P specification LC94217A,
pages 5-9 (interface pinout, data order, timing chart and Table 7).
Reference: https://www.beyondinfinite.com/lcd/Library/Sharp/LM64183P.pdf

This is a first-pass RTL sketch. **No build, simulation, synthesis,
board-level test or physical-panel verification has been performed.**
