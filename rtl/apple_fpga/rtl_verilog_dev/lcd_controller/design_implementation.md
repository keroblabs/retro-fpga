# LM64183P Dual-Scan LCD Controller — Design and Implementation Reference

**Repository:** keroblabs/apple_fpga  
**Branch:** main  
**Directory:** rtl/lcd_controller/  
**Implementation reviewed:** commit 253ac9264534ee85775ce7f08c92db9eaa7ee3a9 (2026-10-12)  
**Target:** Altera/Intel Cyclone IV, 50 MHz external reference, Sharp LM64183P 640 x 480 monochrome dual-scan LCD  
**Status:** implementation-oriented review baseline; RTL has **not** been compiled, simulated, synthesised or verified with hardware  
**Scope:** document the committed source exactly as it exists; identify intended invariants and unverified risks. This document does not modify RTL.

---

## 1. Purpose and boundaries

This is the design and implementation reference for the standalone LM64183P LCD path. It is intended to give RTL reviewers, simulation authors, the memory-controller integrator, and the board designer a single concrete description of:

1. the timing generated from the 50 MHz oscillator;
2. the conversion of Apple II 280/560 x 192 video to a centred 560 x 384 image;
3. how the LCD's two simultaneously scanned 640 x 240 halves obtain **different** Apple II source rows;
4. how a rising/falling CPU-phase memory-fetch interface supplies 28 pixels per word;
5. conversion of the four seven-pixel MAIN/AUX fields into a 28-pixel stream;
6. double buffering and four-bit-per-half LCD serialisation;
7. the exact meanings of control and diagnostic signals;
8. assumptions, non-features, implementation risks, and an actionable verification checklist.

**Important boundary:** this block does not generate Apple II RAM addresses, glyphs, lo-res decoding, IIGS Super Hi-Res video, colour, palette lookup, memory-bank selection, video-page switching, or the address-bit permutation under discussion. It requests **already-rendered monochrome pixels** in the agreed packed word format. The external memory/video path must generate those words. In particular, feeding unrendered text character bytes into the LCD input cannot produce characters correctly.

The implementation is not integrated with the existing rtl/apple2_top.v, rtl/apple2_memory.v, or rtl/apple2_video.v VGA path. The existing IIGS project's system-clock and CPU-clock arrangements should not be assumed to be interchangeable with this experimental 50 MHz design.

## 2. Sources and implementation ownership

| Source | Role | Owned state |
|---|---|---|
| lcd_controller.v | Public wrapper, submodule instantiation, output blanking | None |
| lcd_clock_gen.v | Reference-clock dividers and one-cycle clock enables | 6-bit phase |
| lcd_scan_timing.v | LCD paired-row/column scan, CP1 and S, visibility/pop/flush | scan_row, group_col, cp1, s |
| lcd_fetch_scheduler.v | Request arbitration and independent half-panel source-position tracking | next_row_upper/lower, next_word_upper/lower, prefer_lower, request metadata |
| lcd_pixel_unpack.v | Combinational 32-bit-to-28-pixel mapping | None |
| lcd_pair_buffer.v | Per-half two 56-bit banks and four-pixel serializer | banks, ready bits, read/write bank selection, nibble index, underrun |
| README.md | Concise quick-start, wiring and hardware cautions | None |
| design_implementation.md | This detailed review and verification reference | None |

The wrapper instantiates **two** lcd_pair_buffer instances, one for DU and one for DL. No other top-level module is changed by this documentation commit.

Module-level contracts are described below; the Verilog remains the source of truth when this document and code disagree.

## 3. External interface

Public module: **lcd_controller**, with parameter **BORDER_ON** defaulting to 1'b1.

| Port | Dir. | Width | Meaning |
|---|---|---:|---|
| sys_clk | Input | 1 | Continuous 50 MHz FPGA reference |
| reset_n | Input | 1 | Active-low asynchronous assertion (deassertion must be treated carefully in hardware) |
| video_data | Input | 32 | Packed MAIN/AUX pixels for an outstanding fetch request |
| wide_mode | Input | 1 | 1: 560-wide AUX/MAIN data; 0: duplicate MAIN pixels for 280-wide source |
| cpu_clk | Output | 1 | /48 clock-like CPU phase: ~1.041667 MHz, 50% duty |
| fetch_req | Output | 1 | **Active high**, one requested 32-bit word during the low CPU half-cycle |
| fetch_lower | Output | 1 | **Retained intentionally for debugging**: 0 -> upper buffer, 1 -> lower buffer |
| fetch_apple_line | Output | 8 | Requested original Apple source row, 0..191 |
| fetch_word | Output | 5 | Requested sequential 28-pixel word, 0..19 |
| lcd_s | Output | 1 | LCD frame-start signal S |
| lcd_cp1 | Output | 1 | LCD row-latch signal CP1 |
| lcd_cp2 | Output | 1 | LCD data sampling clock CP2 |
| lcd_du | Output | 4 | Upper panel DU[3:0] |
| lcd_dl | Output | 4 | Lower panel DL[3:0] |
| upper_underrun | Output | 1 | Sticky missing-ready-bank flag for upper path |
| lower_underrun | Output | 1 | Sticky missing-ready-bank flag for lower path |

**Do not remove fetch_lower.** Although fetch_apple_line implicitly identifies the half (0..95 upper, 96..191 lower), fetch_lower is useful for signal capture, waveform inspection, memory-interface checking, and confirming which physical half receives the sampled data. Internally it is required to select a write buffer. Inactive request metadata is not meaningful when fetch_req = 0.

A memory transaction is associated with the tuple **(fetch_req, fetch_lower, fetch_apple_line, fetch_word)**. The word number is an index in rendered-pixel order, **not** a linear Apple II RAM byte offset.

## 4. Display geometry and dual-panel scanning

### 4.1 Native LCD transfer structure

The panel is 640 pixels wide by 480 physical lines, implemented as two independently fed 640 x 240 halves. One LCD scan position presents **both** physical rows simultaneously:

    scan_row = r, where 0 <= r < 240

    upper physical y = r
    lower physical y = r + 240

Each CP2 falling edge samples 4 upper pixels (DU[3:0]) and 4 lower pixels (DL[3:0]), **8 physical pixels per pulse**.

Each half requires 640 / 4 = 160 CP2 transfers per paired scan row. There are 240 paired rows per frame, not 480 CP1 scan positions.

### 4.2 Centred Apple image

The chosen image window is:

    LCD x =  40..599  (560 pixels)
    LCD y =  48..431  (384 pixels)

Everything outside this window is a uniform border (default black). Horizontal regions measured in CP2 4-pixel groups are:

| group_col | LCD x positions | Output |
|---|---|---|
| 0..9 | 0..39 | Border |
| 10..149 | 40..599 | 560 active pixels |
| 150..159 | 600..639 | Border |

Thus one visible panel-half row contains **140** 4-pixel transfers, and there are exactly 10 groups of 56 pixels (10 complete double-buffer banks).

Vertical placement is a 2x nearest-neighbour replication, with 48 lines of border at top and bottom. No interpolation and no fractional horizontal scaling are required.

### 4.3 Source-row equations

For physical LCD coordinate y:

    if 48 <= y <= 431:
        apple_y = floor((y - 48) / 2)
    else:
        blank

For the upper half, physical y = r:

    upper active when 48 <= r <= 239
    upper Apple line = (r - 48) >> 1    // 0..95

For the lower half, physical y = r + 240:

    lower active when 0 <= r <= 191
    lower Apple line = (r + 192) >> 1   // 96..191

These are the transformations implemented in lcd_fetch_scheduler.v using **next_row_upper** and **next_row_lower**; they are not calculated from the current scan_row unconditionally, because a fetch can target the next scan row.

### 4.4 Concrete vertical cases (review table)

| scan_row r | Upper LCD physical y | Upper output | Lower LCD physical y | Lower output |
|---:|---:|---|---:|---|
| 0 | 0 | Blank | 240 | Apple 96 |
| 1 | 1 | Blank | 241 | Apple 96 |
| 2 | 2 | Blank | 242 | Apple 97 |
| 3 | 3 | Blank | 243 | Apple 97 |
| 47 | 47 | Blank | 287 | Apple 119 |
| 48 | 48 | Apple 0 | 288 | Apple 120 |
| 49 | 49 | Apple 0 | 289 | Apple 120 |
| 50 | 50 | Apple 1 | 290 | Apple 121 |
| 100 | 100 | Apple 26 | 340 | Apple 146 |
| 191 | 191 | Apple 71 | 431 | Apple 191 |
| 192 | 192 | Apple 72 | 432 | Blank |
| 238 | 238 | Apple 95 | 478 | Blank |
| 239 | 239 | Apple 95 | 479 | Blank |

**Important:** at scan_row = 0 the upper half is blank but the lower half must display Apple line 96. When the upper half starts Apple line 0 at scan_row = 48, the lower half displays Apple line 120. The upper and lower row streams are deliberately independent.

**The duplicate lines are separate fetches.** The code does not store and repeat an entire Apple line. It uses the same Apple source-row index for two successive *physical* lines, restarts fetch_word at zero for each physical line, and reads the memory again. Therefore a video-memory write between two LCD scans of the same Apple row may appear on the second physical line. This is current behaviour, not necessarily a defect.

### 4.5 Source horizontal indexing

The fetch scheduler emits fetch_word = 0..19. A fetch produces 28 physical LCD pixels (after mapping/duplication).

    active_x_start = 40 + 28 * fetch_word
    active_x_end   = active_x_start + 27

Examples:

| fetch_word | Physical LCD x |
|---:|---|
| 0 | 40..67 |
| 1 | 68..95 |
| 9 | 292..319 |
| 10 | 320..347 |
| 18 | 544..571 |
| 19 | 572..599 |

fetch_word advances **independently for each half** and wraps to zero after 19. The corresponding next_row counter advances one *physical scan row*. Because source-row conversion shifts by one, two adjacent physical scan rows request the same Apple line.

## 5. Clock generation and event-phase definitions

Source: lcd_clock_gen.v. All internal sequential logic runs on **posedge sys_clk**. CPU and CP2 transitions are represented internally by one-system-clock enables; the design does not use posedge cpu_clk or posedge cp2_clk as RTL clock domains.

### 5.1 Frequencies

| Quantity | Formula | Value |
|---|---|---:|
| sys_clk | Board oscillator | 50,000,000 Hz |
| sys_clk period | 1/50 MHz | 20 ns |
| cpu_clk | 50 MHz / 48 | 1,041,666.6667 Hz |
| cpu_clk period | 48 x 20 ns | 960 ns |
| cpu_clk high / low | 24 system cycles each | 480 ns / 480 ns |
| lcd_cp2 | 50 MHz / 16 | 3,125,000 Hz |
| CP2 period | 16 x 20 ns | 320 ns |
| CP2 high / low | 8 system cycles each | 160 ns / 160 ns |
| CP2 per CPU period | 48 / 16 | 3 |
| Dual-panel pixel outputs / CPU period | 3 x (4 + 4) | 24 |
| LCD paired-row period | 160 x 320 ns | 51.2 microseconds |
| LCD frame period | 240 x 51.2 microseconds | 12.288 milliseconds |
| Nominal refresh | 3,125,000 / (160 x 240) | 81.3802083 Hz |

This frame frequency assumes **exactly 160 CP2 pulses per paired row**, no additional blanking CP2 transfers, and the generated CP1/S timing accepted by the panel.

The Apple IIe nominal slow CPU rate 14.31818 MHz / 14 is approximately 1.022727 MHz. This prototype's 1.041667 MHz is approximately 1.85% faster; do not silently treat it as cycle-authentic Apple II/IIGS timing.

### 5.2 Phase counter

A modulo-48 phase counter spans 0..47. Its low four bits set the CP2 phase.

    cpu_clk = (phase < 24)
    cp2_clk = (phase[3:0] < 8)

The following are one-system-clock **enables**, asserted when the current phase has the specified pre-edge value:

| Enable | Old phase / modulus | Edge produced by that sys_clk tick |
|---|---|---|
| cpu_fall_ce | phase == 23 | CPU clock goes 1 -> 0 |
| cpu_rise_ce | phase == 47 | CPU clock goes 0 -> 1 |
| cp2_fall_ce | phase % 16 == 7 | CP2 goes 1 -> 0 |
| cp2_rise_ce | phase % 16 == 15 | CP2 goes 0 -> 1 |
| cp2_advance_ce | phase % 16 == 11 | Serializer/scan advance, **80 ns after CP2 falls** |

Within a CPU period, CP2 edges occur three times. CPU falling aligns with one CP2 falling event; CPU rising aligns with a CP2 rising event.

### 5.3 CP2 data hold and setup

The Verilog supplies the current nibble at a CP2 falling edge and advances the nibble/column **four 50 MHz cycles later**, i.e. 80 ns after that edge.

    CP2 falls (LCD samples DU/DL)
           |--- 80 ns hold ---|  DU/DL can advance
                               |--- 240 ns setup ---| next CP2 fall

This internal 80/240 ns allocation is a nominal logical relationship. Real pin propagation, level shifters, output loading, constraints, skew, and the panel's minimum data setup/hold requirements must be checked with static timing analysis and preferably a scope. The specification values quoted in the README must be checked against the exact LM64183P datasheet and panel variant.

### 5.4 CP1 and S

As coded in lcd_scan_timing.v:

- group_col runs 0..159.
- At the **fall** of CP2 for group 159, CP1 is asserted and S is asserted only when scan_row == 239.
- At the immediately following CP2 **rise**, CP1 is deasserted: nominal CP1 high time 160 ns.
- At the delayed advance following that last group's CP2 fall, group_col wraps to 0 and scan_row increments, or wraps 239 -> 0.
- S remains asserted through the frame-start CP1 falling edge, then is cleared during the first group of the next paired row.

This deliberately treats S as a frame-start marker, not an active-video/blanking indicator. CP1/CP2/S edge ordering remains a **hardware-datasheet verification item**.

## 6. External memory-fetch protocol

Source: lcd_fetch_scheduler.v and lcd_controller.v.

### 6.1 Electrical/logical request meaning

**fetch_req = 1** means a video-data read is requested. It becomes high at the system-clock edge that changes cpu_clk from high to low. It remains valid through that low phase and is cleared at the following rising CPU-phase edge. No request is made when fetch_req is low.

A valid request is accompanied by:

- fetch_lower: 0 upper / 1 lower;
- fetch_apple_line: Apple y 0..191, already accounting for vertical duplication and physical dual-panel offset;
- fetch_word: next horizontal 28-pixel block 0..19.

The memory controller must provide video_data[31:0] with sufficient setup time **before the next CPU rising-edge sampling event** (one low half-cycle = 480 ns nominal). The LCD buffer captures that data on the matching posedge sys_clk at cpu_rise_ce. There is no acknowledged read, data-valid input, retry, stall or timeout.

A timing sketch for one request:

    CPU phase         high       low (480 ns)         high
                          ______                 ______
    cpu_clk         ______|      |_______________|      |____
                                 ^               ^
                                 |               |
                        CPU falling edge    CPU rising edge

    fetch_req             _______|===============|__________
                                 | metadata held |
    video_data                    external memory -> valid by rise

    LCD action             publish request         sample 32-bit word
    Scheduler action       choose half/word        advance issued pointer

The request is launched on a **50 MHz edge**, at which cpu_clk also changes. A downstream synchronous controller should latch/edge-detect the active request once, and must **not** start a new read on every 50 MHz tick for which fetch_req && !cpu_clk is true.

### 6.2 Lower-half indication

Keep fetch_lower externally for debugging, even though it correlates with source line:

    fetch_lower = 0  => fetch_apple_line is in 0..95
    fetch_lower = 1  => fetch_apple_line is in 96..191

These are **verification invariants**, assuming fetch_req is high. fetch_lower is also used inside the LCD wrapper to select which lcd_pair_buffer receives the data on cpu_rise_ce.

### 6.3 Independent request counters and arbitration

The scheduler has two independent physical-row cursors and two independent 5-bit word indexes:

    next_row_upper, next_word_upper
    next_row_lower, next_word_lower

Each half is eligible when:

1. the row being prepared is in that half's visible scan-row range;
2. that row equals the current scan_row **or the immediately next scan row**;
3. that half's write bank has room (upper_can_write or lower_can_write).

On each CPU falling-edge opportunity, if both halves want data, prefer_lower determines which gets priority; it toggles on a selected request. Otherwise the eligible half is selected. When no half needs space, fetch_req stays low.

The scheduler deliberately does **not** insert a hard idle after every sixth request. Its 6:1 fetch-to-idle relationship is an **average load calculation for fully active pixels** (section 8), not a gating counter. Forcing periodic idle cycles could miss a buffer refill deadline.

On cpu_rise_ce with fetch_req high, the appropriate half's fetch_word increments. After word 19, it wraps to 0 and advances that half's physical row by one, preserving each Apple's source line on two consecutive physical rows.

Invisible rows advance their cursor with the scan rather than issuing memory requests; the immediately next row may be prefetched once it becomes visible.

### 6.4 Memory controller responsibilities

The LCD path does not know Apple II physical RAM addressing. Given fetch_apple_line and fetch_word, the external block must:

- decode Apple II display modes and the effective page;
- map that Apple line to text, lo-res, hi-res, or other source storage as appropriate;
- implement the planned MAIN/AUX word/bit swapping (not defined here);
- provide already-rendered monochrome pixels, including character/graphics conversion where needed;
- supply the requested packed word within the half-cycle deadline;
- hold data and the relevant wide_mode selection through capture;
- coordinate video reads with CPU access, writes, DMA and memory timing.

The separate fetch_lower signal does **not** imply separate physical memories. It indicates which physical LCD buffer consumes the word; the external memory mapping is free to share underlying RAM.

## 7. Packed 32-bit input format and bit order

Source: lcd_pixel_unpack.v.

Each 32-bit word contains four 7-bit groups, with bit zero of each group corresponding to its **leftmost** pixel. Bit 7 of each byte lane is not a pixel and is ignored.

| Word bits | Field | Horizontal source order |
|---|---|---|
| [6:0] | AUX | AUX pixels 0..6 |
| [7] | Ignored | n/a |
| [14:8] | MAIN | MAIN pixels 0..6 |
| [15] | Ignored | n/a |
| [22:16] | AUX+1 | Following AUX pixels 0..6 |
| [23] | Ignored | n/a |
| [30:24] | MAIN+1 | Following MAIN pixels 0..6 |
| [31] | Ignored | n/a |

### 7.1 wide_mode = 1: 560-pixel output

One memory word maps directly to 28 output pixels:

    output pixels  0.. 6 <- AUX[0..6]
    output pixels  7..13 <- MAIN[0..6]
    output pixels 14..20 <- AUX+1[0..6]
    output pixels 21..27 <- MAIN+1[0..6]

The Verilog concatenation stores these with **pixel 0 at pixels[0]**. This is intentional even though the concatenation itself is written from the high field down to the low field.

### 7.2 wide_mode = 0: 280 -> 560

Each of the 14 MAIN bits becomes two consecutive physical pixels:

    output[ 2*i ] = MAIN[i]   for i=0..6
    output[ 2*i+1] = MAIN[i]

    output[14+2*i] = MAIN+1[i]  for i=0..6
    output[15+2*i] = MAIN+1[i]

AUX and AUX+1 do not contribute in this mode. **Duplication is per individual pixel**, not duplication of a seven-bit field as a whole. 20 input words represent 280 unique source bits and generate 560 physical pixels.

### 7.3 Example verification patterns

Use independently chosen distinguishable patterns in all four 7-bit fields:

- AUX = alternating bits;
- MAIN = a single asserted bit at the start;
- AUX+1 = a different single asserted bit;
- MAIN+1 = an asserted bit at the end;
- set all four ignored bits to both 0 and 1 in repeated tests.

Verify that ignored bits do not affect the rendered 28 bits. In wide mode the four groups must appear in AUX, MAIN, AUX+1, MAIN+1 order. In narrow mode every MAIN bit appears twice in immediate succession, and changing AUX inputs has no effect.

The current wide_mode is applied **combinationally at the capture edge**. There is no stored per-word mode tag: changing it mid-word/mid-line can create visible discontinuities.

## 8. Double-buffer design and throughput

Source: lcd_pair_buffer.v, instantiated as u_upper and u_lower.

### 8.1 Physical storage

Each panel half contains two 56-bit banks:

    UPPER: bank0[55:0], bank1[55:0]
    LOWER: bank0[55:0], bank1[55:0]

Total implemented pixel storage is 4 x 56 = **224 bits / 28 bytes**, excluding state registers.

Each bank takes exactly **two** 28-pixel writes:

    first memory word  -> bank[27:0]
    second memory word -> bank[55:28]
    ready[bank] <- 1

It then produces exactly **14** CP2 four-pixel transfers. The next bank is filled while the current ready bank is drained.

The active window consumes 560 / 56 = **10 full banks** per visible half-row: 20 external memory words per visible half-row.

### 8.2 Read/serialization semantics

For each four-pixel LCD transfer:

1. The combinational low four bits of the selected ready bank drive the LCD nibble.
2. DU/DL bit wiring is **MSB first on the physical bus**: data[0] -> DU3/DL3, data[1] -> DU2/DL2, data[2] -> DU1/DL1, data[3] -> DU0/DL0.
3. CP2 falls and the LCD samples the still-stable nibble.
4. After 80 ns, pop shifts that read bank **right by four bits**.
5. rd_group advances; when rd_group == 13 the bank's ready bit clears, rd_group returns to zero and rd_bank toggles.

The nibble is not a CPU byte and not an eight-bit pixel word. **One CP2 pulse outputs two nibbles simultaneously**, one for each LCD half, which together constitute eight physical pixels.

### 8.3 Buffer/control state

| Signal | Meaning |
|---|---|
| ready[1:0] | Each 56-bit bank has received both 28-bit writes and can be read |
| wr_bank | Bank targeted by incoming words |
| wr_second | 0: next word is first half; 1: next word is second half |
| rd_bank | Bank currently serialised |
| rd_group | Next nibble position within current 56-bit bank (0..13) |
| can_write | !ready[wr_bank] (the scheduler's flow-control condition) |
| pop | Advance a 4-pixel nibble after the panel has latched it |
| flush | Reinitialise both banks and read/write pointers at the half's final active row |
| underrun | Sticky flag asserted when pop occurs without ready[rd_bank] |

flush has priority over write/pop and clears bank/pointer state. **flush does not clear the sticky underrun flag**; only reset does.

If the current read bank is not ready, lcd_nibble is driven to 0000. This is a diagnostic fallback, **not** the configurable black border value. In the implemented polarity, such missing pixel data may appear white; the sticky underrun flag is the reliable indication.

### 8.4 Bandwidth derivation

A CP2 transfer outputs 4 pixels per half. With three CP2 pulses per CPU cycle:

    consumption per half = 3 * 4 = 12 pixels / CPU cycle
    combined consumption = 24 pixels / CPU cycle

Each external fetch yields 28 pixels for **one** half.

When both halves show active content:

    2 * 12 / 28 = 6/7 memory fetches per CPU cycle (average)

Equivalently, across 7 CPU periods:

    Display consumption = 7 * 12 = 84 upper pixels + 84 lower pixels
    Memory supply        = 3 * 28 = 84 upper pixels + 84 lower pixels
    Requests             = 3 upper + 3 lower = 6 requests
    Remaining            = 1 idle CPU period (on average)

For a single full active horizontal region:

    140 CP2 pulses / 3 = 46 2/3 CPU periods
    20 upper fetches + 20 lower fetches = 40 requests
    Average active-region occupancy = 40 / (46 2/3) = 85.714%

Over a complete paired scan row (including both borders):

    160 / 3 = 53 1/3 CPU periods
    40 fetches if both halves active -> 75% of row time

A 56-pixel bank lasts:

    56 / (4 * 3) = 4 2/3 CPU periods = 4.48 microseconds

Two 28-pixel writes refill one such bank in two CPU periods for that half. With both halves active, filling the next 56-pixel bank on **each** half requires four memory cycles total: nominal 3.84 microseconds. The theoretical headroom per 4.48-microsecond consumption interval is **0.64 microseconds**. This is a bandwidth calculation, not proof of deadline safety.

Per completed frame:

    192 active physical rows per half
    20 28-pixel words per active row
    3840 words per half, 7680 total
    7680 * 28 = 215040 active output pixels per frame
    7680 * 81.3802083 = 625000 memory words per second (average over frame)

The 144 middle paired rows (scan_row 48..191) have **both** halves active. Rows 0..47 are lower-only; rows 192..239 are upper-only. The scheduler can exploit single-half periods to fill the active half.

### 8.5 Prefetch strategy

Each half may fetch the **current** physical row or the **next** physical row, never arbitrarily far ahead. The right border of one row and left border of the next create a natural opportunity to prepare its first full bank before active pixels start.

There is no full-line buffer. Prefetch is constrained by the pair-bank write availability and by the scheduler's row-proximity rule.

No explicit memory response handshake exists. If data arrives late or the prefetch policy fails to keep up, correctness is not guaranteed even though average throughput is adequate.

## 9. Scan timing, border mux and buffer flush

Source: lcd_scan_timing.v and lcd_controller.v.

The scan generator keeps **scan_row** (0..239) and **group_col** (0..159). It increments group_col at each cp2_advance_ce, wraps at 159, then increments scan_row. A frame wraps scan_row from 239 to 0.

Outputs are gated as follows:

    visible_col = (group_col >= 10) && (group_col < 150)

    lcd_du = (scan_row >= 48 && visible_col)
             ? upper_nibble : {4{BORDER_ON}}

    lcd_dl = (scan_row <= 191 && visible_col)
             ? lower_nibble : {4{BORDER_ON}}

With default BORDER_ON = 1, the borders present 4'b1111 on both panels. This choice relies on the panel's documented ON/black polarity; verify polarity on hardware.

pop occurs at cp2_advance_ce **only** when the corresponding half is visible and the horizontal group is inside the active region. There is no pop during borders. Thus 140 pops per visible half-row and 10 completed 56-pixel banks are required.

Buffer resets at the end of their respective visible portions:

- upper_flush: end of scan_row == 239;
- lower_flush: end of scan_row == 191.

No normal flush occurs between the two physically duplicated scans of a single Apple source row. They are displayed by successive fetch sets, with the same source line index and independently progressed buffer contents.

## 10. Reset, initial startup and status behaviour

reset_n = 0 asynchronously forces:

- clock phase = 0;
- CP1, S, row and column indices to zero;
- fetch counters and request state to zero;
- buffer bank contents, ready flags and pointers to zero;
- underrun flags to zero.

After deassertion, scan_row starts at 0; the **lower half** immediately needs Apple line 96 when the horizontal active area begins. There is an initial ten-CP2-pulse (3.2 microsecond) left border before active pixels, but there is no dedicated wait-for-prefill state.

Therefore the implementation needs a startup timing test. The first frame may contain incomplete lower-half pixels, and subsequent no-underrun behaviour is **not yet proven**.

The flags upper_underrun and lower_underrun are sticky until reset. They do not distinguish one-off startup events, memory latency errors, bank starvation, or scheduling bugs. Clearing a buffer with flush does not clear its underrun.

A production integration may need a blank-until-primed mechanism, explicit memory-ready protocol, or separate debug counter(s) after the first simulations. Such mechanisms are **not present** in the committed RTL.

## 11. Detailed review of fetch addressing

The following describes the actual pointer semantics that should be inspected on a waveform:

1. **Physical scan_row** follows the LCD timing, not the CPU address bus.
2. **next_row_upper/lower** tell the memory scheduler which physical half-row it is currently preparing, possibly scan_row + 1.
3. **next_word_upper/lower** select 28-pixel groups within *that physical row*.
4. On a valid CPU falling-edge request, fetch_apple_line is calculated from the chosen next_row with the equations in section 4.3; fetch_word is the chosen half's current word.
5. On the matching rising edge, a word is captured into that half's write bank; the chosen word pointer increments.
6. After word 19, that half's word pointer wraps and **its physical row pointer increments**; source-line conversion still returns the same Apple line on the next physical row because of the right shift.
7. During invisible parts of the frame the row pointer follows the scan without memory reads; visible next-row prefetch may start when the next row is one step away.

For example, two consecutive upper-panel physical rows:

    next_row_upper 48, words 0..19 -> fetch_apple_line 0
    next_row_upper 49, words 0..19 -> fetch_apple_line 0
    next_row_upper 50, words 0..19 -> fetch_apple_line 1

And two consecutive lower-panel physical rows:

    next_row_lower 0, words 0..19 -> fetch_apple_line 96
    next_row_lower 1, words 0..19 -> fetch_apple_line 96
    next_row_lower 2, words 0..19 -> fetch_apple_line 97

These sequences are **intended** and directly reviewable. They must be confirmed by simulation, especially at row 0, 47/48, 191/192, and 239/0 transitions.

## 12. External integration example (conceptual, not drop-in code)

A memory controller clocked by the same 50 MHz reference could implement this conceptual flow:

    if (fetch_req rises while cpu_clk is low):
        latch fetch_lower, fetch_apple_line, fetch_word
        request the matching Apple II video read
        assemble 32-bit pixel word

    before next cpu_clk rising event:
        drive video_data with the complete requested 32-bit word
        keep it stable through the sampling edge

    LCD controller automatically:
        captures the data at cpu_rise_ce
        expands 32 -> 28 pixels according to wide_mode
        writes the proper upper/lower double-buffer half
        increments its requested-word pointer

The active-high level fetch_req && !cpu_clk should be treated as **a level indicating an outstanding single request**, not as a pulse every sys_clk. A registered edge detector or a shared CPU falling-phase enable is suitable.

The existing project's video arbiter must be assessed for 480 ns request-to-data latency, especially if the underlying memory is SDRAM and already busy with CPU/other DMA traffic. This proposed interface cannot stretch the low phase or wait for an arbitrated completion.

## 13. Functional invariants for verification

The verification environment should assert, where applicable:

**Clock and scan**
- cpu_clk has exactly 24 high and 24 low system cycles per period.
- CP2 has exactly 8 high and 8 low system cycles per period.
- Three CP2 falling edges occur per CPU period.
- Exactly 160 CP2 falling edges per scan_row; scan_row increments modulo 240.
- Exactly 38400 CP2 falling edges and 240 CP1 strobes per full frame.
- S identifies only the frame-start CP1 event, not each scan row.
- CP2-to-DU/DL hold/setup satisfies the intended enable spacing.

**Pixel and geometry**
- No active upper pixel on scan_row < 48.
- No active lower pixel on scan_row > 191.
- Neither panel displays non-border data for group_col < 10 or >= 150.
- Active x is 40..599 and physical active y is 48..431.
- Exactly 140 four-pixel groups per active half-row.
- Every valid fetch_word is 0..19.
- Upper fetch_apple_line is 0..95; lower is 96..191.
- Every consecutive duplicated physical row requests the same Apple source line.
- wide_mode decoding obeys section 7 and first pixel maps to DU3/DL3.

**Memory and buffers**
- A request is issued on CPU falling phase, sampled at the following rising phase.
- fetch_lower and source line are consistent whenever fetch_req = 1.
- No pointer advances on an idle CPU slot.
- Each 56-bit bank becomes ready only after two 28-bit writes.
- The write side must not overwrite a still-unread bank.
- Each ready bank serves 14 successive four-pixel groups in order.
- Read and write bank rotations are independent but remain in sequence.
- No continuous-display underruns after startup stabilisation, including at both-half-active rows.
- Flush resets the correct half after its last visible row.
- Request count and x/y source ordering agree with the golden image model.

**System integration**
- Only one external RAM transaction is launched per fetch_req high phase.
- video_data is stable before capture, regardless of arbitration.
- No unsupported change of wide_mode while the corresponding words are captured.
- All LCD pins meet the actual electrical and timing constraints.

## 14. Recommended test matrix

| ID | Test | Stimulus and primary expected result |
|---|---|---|
| CLK-01 | Dividers | 50 MHz in; /48 CPU and /16 CP2 with correct phase/enables |
| CLK-02 | Pixel hold | Data changes at delayed advance, not CP2 falling edge |
| LCD-01 | Frame dimensions | 160 CP2 transfers x 240 scan rows, 81.38 Hz nominal |
| LCD-02 | Horizontal borders | groups 0..9 and 150..159 equal BORDER_ON |
| LCD-03 | Vertical borders | upper rows 0..47 blank, lower rows 192..239 blank |
| LCD-04 | Frame marker | Verify CP1 and S sequence over 239 -> 0 |
| MAP-01 | Upper line zero | physical y 48,49 both source line 0 |
| MAP-02 | Lower line 96 | scan row 0,1 both source line 96 |
| MAP-03 | Both active | scan 48: upper 0 and lower 120 |
| MAP-04 | Mid-frame pairs | scan 100: upper 26/lower 146 |
| MAP-05 | Boundary lines | scan 191 -> 192 changes from dual-active to upper-only |
| MAP-06 | End of frame | scan 239 upper 95; scan 0 lower 96; both word indices restart correctly |
| MAP-07 | Horizontal last fetch | words 0..19 cover x40..599, no word20 |
| PIX-01 | Wide mode | AUX/MAIN/AUX+1/MAIN+1 ordering, all 28 output bits |
| PIX-02 | Narrow mode | Every MAIN and MAIN+1 pixel duplicated *individually* |
| PIX-03 | Ignored bits | Bits 7,15,23,31 independently toggled with no output change |
| PIX-04 | Four-lane order | leftmost pixel on DU3/DL3, next on DU2/DL2 |
| BUF-01 | Bank fill | Two 28-bit captures assert ready on the selected bank |
| BUF-02 | Bank drain | 14 pops yield 56 pixels in order and rotate read bank |
| BUF-03 | Ping-pong | Alternate A/B writes and reads across several full visible rows |
| BUF-04 | Simultaneous operations | Reads and writes at same 50 MHz edge; no lost words or overwrite |
| BUF-05 | Backpressure | Full write bank prevents request; fetch pointer does not skip |
| BUF-06 | Startup | From reset, first lower active row must be inspected for underrun |
| BUF-07 | End active area | Flush boundary cannot discard unconsumed line data |
| FETCH-01 | Alternation | Both halves eligible: fetch_lower alternates as space permits |
| FETCH-02 | Single half | Outside paired middle zone, only visible half is fetched |
| FETCH-03 | Prefetch | Next row starts when within one scan position |
| FETCH-04 | Bandwidth | 40 words per both-active paired row, deadlines checked, no steady underrun |
| MEM-01 | Protocol | Data accepted only at expected CPU rising edge |
| MEM-02 | Late memory | Inject latency to expose missing ready/valid handling |
| MEM-03 | Mode stability | Change wide_mode only between stable pixel groups/lines |
| SYS-01 | CPU contention | Stress maximum CPU traffic against worst-case dual-half LCD reads |
| SYS-02 | Reset during display | Verify state recovery and proper frame-start behaviour |
| PHY-01 | Level shifting | Verify Cyclone IV 3.3 V to panel 5 V logic compatibility |
| PHY-02 | Bias/power | Check panel supply/bias/backlight and DISP start/stop sequence |

### 14.1 Suggested golden reference model

A self-checking testbench can build the expected physical pixel image from 192 source rows, each 280 or 560 pixels wide.

For a physical pixel (x, y):

    if x < 40 or x >= 600 or y < 48 or y >= 432:
        expected = BORDER_ON
    else:
        sx = x - 40
        sy = (y - 48) >> 1
        if wide_mode:
            expected = apple_560[sy][sx]
        else:
            expected = apple_280[sy][sx >> 1]

At each CP2 falling edge, compare the **four** expected pixels for physical y=scan_row against DU3..DU0, and the four expected pixels for y=scan_row+240 against DL3..DL0. The first group corresponds to x=0..3, the second to x=4..7, and so on.

Use deterministic per-row/per-column patterns, not just all-black and all-white frames: checkerboards, ramps, isolated dots at both sides, a different signature in every Apple source line, and distinguishable upper versus lower source rows. This catches swapped bits, panels, rows, off-by-one words, and double-scaling mistakes.

For a dynamic-memory test that modifies an Apple source row between its two physical scans, expect the two physical lines to **potentially differ**, because this implementation refetches each line; compare against the actual reads accepted at each CPU rise rather than an immutable frame snapshot.

## 15. Open assumptions and review findings

The following are **explicit review items**, not claims that the implementation has already passed.

1. **No RTL simulation or synthesis has been run.** Syntax, tool compatibility, inferred hardware, CP1/S edge alignment, timing and steady-state underflow freedom are unverified.
2. **No memory latency handshake.** The protocol assumes the word can be produced within a 480 ns low phase. Arbiter wait states, stalls and delayed SDRAM completions are currently unsupported.
3. **No framebuffer.** All data is fetched just in time; periodic average bandwidth is sufficient mathematically, but peak and boundary deadlines require a cycle-accurate proof.
4. **Two physical scan lines per Apple source line are refetched.** This is intentional. Snapshot-exact pixel equality is not guaranteed when video RAM is modified between the two reads.
5. **Buffer readiness and simultaneous read/write corners must be exercised.** can_write only tests the selected write bank's ready bit. Carefully review transitions with wr_en and pop simultaneously, especially on a bank-release boundary.
6. **First-frame startup is not guaranteed clean.** The top-left upper half is blank, while the lower half starts showing source line 96 from scan_row 0. Startup data availability and underrun reporting need verification.
7. **No independent panel disable/power sequencer.** S, CP1, CP2 and DU/DL do not replace DISP control, power/bias regulation, CCFT backlight control, or safe panel sequencing.
8. **Monochrome rendered bits only.** The source does not implement text glyph generation, lo-res conversion, DHGR colour/artifact handling, or IIGS SHR. Those belong to the upstream rendering integration.
9. **wide_mode is not queued alongside the fetched word.** It must agree with the data being captured on the CPU rising edge.
10. **The 50 MHz-derived cpu_clk is an experimental slow CPU clock.** The existing Apple IIGS FPGA has separate original-clock/timing constraints; integration requires an explicit system-wide clock decision.
11. **LCD bus and polarity are hardware assumptions.** Confirm LM64183P signal ordering, input thresholds, 5 V levels, CP1/S phases, polarities, setup/hold, frame range and any AC coupling requirements from the exact panel datasheet before wiring hardware.
12. **Pin-level timing requires constraints.** 80 ns hold in RTL is not automatically a guaranteed 80 ns at the panel pins, especially across any level translators or board traces.
13. **No user-controlled refresh adjustment.** Nominal 81.38 Hz derives rigidly from 50 MHz; oscillator tolerances and pin timing must be considered separately.

A successful HDL build is not sufficient to close these. Each needs an appropriate functional, timing or hardware verification result.

## 16. Proposed order for verification and integration

**Stage A — independent logical unit tests.** Compile/lint all six Verilog source files and test lcd_clock_gen, lcd_pixel_unpack, lcd_pair_buffer, and lcd_scan_timing separately with small directed testbenches.

**Stage B — scheduler/reference-memory integration.** Connect lcd_controller to a deterministic 32-bit pixel source that responds with the requested data in the CPU low phase. Inspect request tuples, missed deadlines, buffer-ready signals, and the complete 240-paired-row scan across several consecutive frames.

**Stage C — pixel-level golden comparison.** Reconstruct all 640 x 480 physical outputs from DU/DL sampled at CP2 falling edges. Compare against section 14.1 for wide and narrow modes and for upper/lower boundary conditions. Confirm that every Apple row is fetched twice.

**Stage D — real memory controller.** Implement Apple II logical addressing and bit permutation from (fetch_apple_line, fetch_word), then test with competing CPU memory traffic and realistic RAM latency. If the 480 ns contract cannot always be met, define a revised handshake or deeper buffering before hardware integration.

**Stage E — Cyclone IV timing and panel bring-up.** Add proper timing constraints, validate 5 V panel interfacing, ensure supply/bias/backlight sequence and DISP control, inspect CP2/CP1/S/DU/DL on an oscilloscope, and test worst-case patterns at the intended refresh.

No stage above is marked complete by this document.

## 17. Relationships to existing repository code

- The Apple IIGS core currently includes rtl/apple2_video.v and submodules under rtl/apple2_video/, primarily designed for VGA and including additional legacy and SHR rendering features.
- rtl/apple2_memory.v and submodules under rtl/mmu/ own the memory-controller/arbiter and their existing video-fetch contract.
- This LCD controller is a **separate experimental path**. Its fetch_apple_line + fetch_word interface must not be assumed to be plug-compatible with the existing v_scan_line + video_data_req + video_data_valid interfaces.
- The current README contains quick operational notes; this document provides the detailed implementation rationale and verification expectations.

## 18. External reference

Original Sharp LM64183P specification, LC94217A (interface, 640 x 480 dual-scan format and timing/electrical tables), linked in the existing README:

https://www.beyondinfinite.com/lcd/Library/Sharp/LM64183P.pdf

Treat the exact datasheet and measured board timing as authoritative for physical signal validity. This reference here is informational; the electrical timing and polarity assertions in the RTL still require verification.

---

**Summary:** The committed LCD block is designed to drive a 640 x 480 dual-scan LM64183P at approximately 81.38 Hz, rendering a centred 560 x 384 Apple II image from 280/560 x 192 input. Two independently addressed panel-half fetch streams, separate 56-bit double buffers, and a 4+4-bit 3.125 MHz transfer interface reconcile the dual-scan panel with the proposed 50 MHz / 48 CPU-phase memory contract. The fetch_lower pin remains available explicitly for debug. This is the implementation baseline; correctness and hardware timing remain subject to the verification plan above.
