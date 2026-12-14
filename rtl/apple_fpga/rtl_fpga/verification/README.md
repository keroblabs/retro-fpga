# Apple VGA/memory — headless frame verification

This project is separate from the interactive SDL verification. It builds a
fresh Verilated **production** `apple_vga_memory` using only the RTL in
`rtl_fpga`. No CPU core or Apple MMU is instantiated. The CPU-bus, pin-level
SDRAM and VGA capture models and their small C support library in `harness/`
are unmodified copies from the working standalone verification at
`3332d6e8cd5116a4ad4becf91479351229779a0e`. They are local to this suite so it survives archiving
`rtl_verilog_dev`. The interactive project remains separate; its reset initializer now matches the removed video region port.

## Run (from retro-fpga root)

```sh
V=rtl/apple_fpga/rtl_fpga/verification
cmake -S "$V" -B "$V/build" -DCMAKE_BUILD_TYPE=Release
cmake --build "$V/build" --parallel 4
ctest --test-dir "$V/build" --output-on-failure
```

CMake uses the Verilator package (the local `~/Tools/verilator` installation
is a search hint). If necessary set `VERILATOR_ROOT` to the installation
root or pass `-Dverilator_DIR=/path/to/verilator/package`. No SDL library or
display server is required. The character ROM is selected by absolute path
from the current production tree, for both the reference and Verilated RTL.

Run an individual case, list registered cases, or request image output:

```sh
ctest --test-dir "$V/build" -R '^video.text80$' -V
ctest --test-dir "$V/build" -N
(cd "$V/build" && ./video_tests dhires_color --dump)
```

Failures in frame comparison automatically emit `<case>-actual.ppm` and
`<case>-expected.ppm` in the working directory. Use `--dump` to write these
on success too. The PPM files are 640x480, while the comparison includes all
1280x960 samples in the original VGA capture's 2x2 expansion. CTest returns
nonzero if any case fails. Diagnostics show the first eight pixel differences
with coordinates and expected/actual RGB565, and report sticky RTL errors
or bus/raster timeouts separately.

## First regression matrix

- TEXT40 on both pages, TEXT80, alternate character bank/page 2,
  and expanded AUX bank isolation (replaces the old region 2 case).
- LORES and double LORES, both nibbles, all 16 colour indices.
- HIRES and DHIRES, monochrome and digital artifact colour.
- Mixed graphics/text, 40 and 80 columns, line 160 boundary.

Every case writes deterministic nonuniform patterns into every displayed
cell (both MAIN and AUX), using the real queued CPU bus driver. The model
responds to physical SDRAM commands; no direct framebuffer or SDRAM preload
is used. Representative CPU readbacks are also checked. After the last write
the test waits for two retrace callbacks, discarding the possibly partial
first frame. The independent C++ reference uses Apple logical screen
coordinates and data patterns, not RTL internal addresses or fetch counters.
It calculates expected pixels for the entire frame, including borders,
duplicated rows, pixel widths, MAIN/AUX order, screen holes and page selection.
The reference reads the same production font asset; it tests font addressing
and rendering, not the historical authenticity of the font bytes.

The suite separately checks total raster samples, active samples, HSYNC and
VSYNC low samples over complete frames, and the sticky overrun, underrun
and fetch-error indicators. Timeouts and comparisons remain active in Release.
Each CTest runs in a new process, isolating the original models' global state.

## Scope and remaining work

This is the initial end-to-end regression at the default 100.7 MHz / CAS 2.
The artifact oracle checks the documented **digital** colour algorithm and
RGB444 palettes, not analog NTSC fidelity. Normal/alternate text is tested
before the first flash transition. Future additions: inverse/flashing glyphs,
dynamic mode/page/80STORE transitions (with the Apple MMU), concurrent
CPU writes during scan, explicit reset and refresh-stress cases, both clock
profiles/CAS latencies, independent HGR/DHGR colour reference vectors, and
hardware scan/SDRAM timing on Cyclone V. No existing production RTL has
been changed to make these tests pass. A failure is evidence to investigate,
not a reason to silently alter the expected pixels.

The suite was authored against the named working baseline; its execution
and any new PASS results must be established on the developer machine.

## Phase 2 — character and digital artifact accuracy

Phase 1's 13 tests passed on the developer machine (owner report,
12 December 2026, commit `9c2777a7bcf4fbe2bd10a062abaee2c66c6b6a68`). The six new cases are labelled
`phase2` and preserve all original test names:

```sh
ctest --test-dir "$V/build" -L phase2 --output-on-failure
ctest --test-dir "$V/build" -R '^video.flash40$' -V
```

| Case | Acceptance |
|---|---|
| glyph40_alt | All 256 codes in MAIN, ALTCHAR enabled, eight glyph rows |
| glyph80 | All 256 codes in both MAIN and AUX, ALTCHAR disabled, page 2 |
| flash40 | All codes, both flash phases and transitions at frames 15/16 and 30/31 |
| flash80_alt | All codes in both banks; ALTCHAR glyphs and normal/inverse text remain stable throughout the same flash cycle |
| hires_vectors | All 32 combinations of previous/current/next bit, parity and bit 7, including byte and packed-word crossings |
| dhires_vectors | All 16 solid fills; 64 window/phase combinations, byte and word crossings, line end padding and varying ignored bit 7 |

The flash tests compare a stable initial frame and frames 14, 15, 16, 17,
29, 30, 31 and 32. They count VSYNC-driven retrace callbacks rather than
reading internal flash state. Failure images include the frame number.
The expected initial phase is inverse for flashing codes, followed by
normal after 15 frames. Normal codes $80-$FF must never flash; inverse
codes $00-$3F must remain inverse; ALTCHAR disables flashing in $40-$7F.
The ROM address oracle is based on character classes, not the current
Verilog Boolean expression. The reference still shares the character
asset, so authentic glyph artwork is not independently certified.

**Confirmed failing regressions (owner report, 12 December 2026):**
The pre-fix `video_data.v` uses `cur_byte[7] & ~flash_pending` to select
normal/inverse font storage. The old expression inverts normal characters during
the second phase and never make $40-$7F flash. The owner reported 4/6 Phase 2 tests passing; `flash40` and `flash80_alt`
failed at baseline `b9bc40fc461513f5b16c7e388520646f843f403e`. The correction selects the normal ROM bank
for all high-bit-set characters and for $40-$7F only when ALTCHAR is off
and the captured flash phase is high. The existing module-level
`video_data_tb.sv` oracle also used the faulty expression; it now selects
banks by independent character classes. The Phase 2 frame oracle and
stimulus remain unchanged. The corrected RTL passed all 19 cases on devel.

Colour vectors are checked against the existing digital rendering contract,
including the literal 16-entry DHGR solid-colour table (e.g. AUX/MAIN bytes
08/11/22/44 = deep red and 11/22/44/08 = dark blue). Coverage checks on the
stimulus fail if any promised combination is absent. This is not an analog
NTSC fidelity claim. Both clock profiles, dynamic mode changes and stress
remain later phases. The corrected RTL passed on devel before the single-instance map change.

## Phase 3 — dynamic video operation

Phase 2 acceptance: developer reported **19/19** tests passing after the
flash correction at `d08516cf4cccaaa331672b7fe2abb936994b453a` (12 December 2026).
Nine additional cases are labelled `phase3`:

| Case | Acceptance |
|---|---|
| live_pages | Preload both text pages; flip 40/80-column pages and return without rewriting |
| live_hires_pages | Preload both graphics pages and flip in HGR/DHGR colour without rewriting |
| live_modes | TEXT40/80, LORES/DLORES, HGR/DHGR mono and colour, MIXED40/80 and back |
| live_altchar | Switch ALTCHAR repeatedly without reset (replaces live_region_alt) |
| scroll40 | Two successive upward text scrolls using real CPU reads and writes |
| scroll80 | Same operation in both displayed banks |
| active_text_writes | Update already-scanned and not-yet-scanned rows in the same frame; verify current/next/restored frames |
| active_hires_writes | Same experiment on two DHGR colour source lines |
| midframe_page | PAGE2 switch at active VGA row 200, compare upper/lower regions, then exact next frame |

All tests retain the existing CPU/SDRAM/VGA models and check sticky errors
and complete raster counts throughout. Each case starts with one reset;
no reset or direct storage access occurs during a transition. Vblank changes
must be visible in the **first** following captured frame. The midframe
page switch deliberately excludes 16 VGA rows (192–207) from the split-frame
comparison to allow nearby prefetched lines; the complete subsequent frame
is exact. This does not specify cycle-exact tearing. Active writes are timed
from external DE samples, not internal RTL counters. Early rows must remain
old in that frame, late rows must reflect the writes, and the next full frame
must contain both updates. Scroll checks compare completed frames after the
copy; they do not require an atomic frame update while software scrolls.

```sh
cmake --build "$V/build" --parallel 4
ctest --test-dir "$V/build" -L phase3 --output-on-failure
ctest --test-dir "$V/build" --output-on-failure
(cd "$V/build" && ./video_tests active_text_writes --dump)
```

The test driver controls the wrapper's public switch inputs, not Apple I/O
addresses. Real soft-switch access, 80STORE, and mixed-mode changes inside
an already-prefetched line remain integration or more precise timing work.
ALTCHAR transition case uses all character codes and asserts that checkpoints precede the first flash transition;
full flash-cycle tests remain Phase 2. No production RTL or original SDL project
was changed. The nine scenarios passed at the pre-map-change baseline.

## Phase 4 — memory stress, refresh and reset recovery

Phase 3 acceptance: developer reported **28/28** passing at
`4ac88407ffebd1cdb5fd877810fa8462e4511c7b` (12 December 2026). Four new tests are labelled `phase4`.

| Case | Acceptance |
|---|---|
| cache_coherence | Conflicting 1 KiB-spaced tags; instruction/data reads before and after writes; neighbour byte preservation; all banks and lanes |
| memory_random | Fixed-seed byte scoreboard across all 17 Apple RAM banks plus wider backing storage; mixed reads, instruction reads and writes; at least 50,000 operations and eight raster intervals |
| refresh_traffic | Sustained cache-hit bursts, writes and random reads; verify each captured frame during traffic |
| reset_recovery | Cancel unread completion, armed write and queued write; retained RAM, fresh cache, initialization, refresh and identical graphics after reset |

The external pin observer checks the programmed CAS mode, all physical banks
and write lanes during traffic, and maximum command-to-command refresh gap
against floor(CLOCK_HZ*tREFI/1e9). It does not infer refresh from a cache hit
or an internal debug flag. The functional SDRAM model does not simulate
physical cell leakage, electrical timing or board timing; this checks
controller command scheduling, not physical retention. The displayed
DHIRES colour image is checked under stress; non-video writes must not
corrupt it. Reset explicitly resets the host capture observer but not RAM.

Default profile (100.7 MHz CAS 2, tREFI 7812 ns):

```sh
cmake -S "$V" -B "$V/build" -DCMAKE_BUILD_TYPE=Release
cmake --build "$V/build" --parallel 4
ctest --test-dir "$V/build" -L phase4 --output-on-failure
ctest --test-dir "$V/build" --output-on-failure
```

Alternative supported profiles, each isolated from the default model:

```sh
for hz in 100700000 50350000; do
    for cl in 2 3; do
        B="$V/build-${hz}-cl${cl}"
        cmake -S "$V" -B "$B" -DCMAKE_BUILD_TYPE=Release \\
            -DVIDEO_CLOCK_HZ="$hz" -DVIDEO_CAS_LATENCY="$cl" || break 2
        cmake --build "$B" --parallel 4 || break 2
        ctest --test-dir "$B" --output-on-failure || break 2
    done
done
```

Shorter refresh interval stress (100.7 MHz CAS 2):

```sh
B="$V/build-fast-refresh"
cmake -S "$V" -B "$B" -DCMAKE_BUILD_TYPE=Release -DVIDEO_REFI_NS=1953
cmake --build "$B" --parallel 4
ctest --test-dir "$B" -L phase4 --output-on-failure
```

The conditional CMP0144 policy setting removes the developer warning on
newer CMake without raising the minimum supported CMake version. Generated
clock and refresh settings are explicit in both RTL and host compilation.
At the Phase 4 baseline no production RTL or original harness source was
modified. The owner subsequently reported all profiles passing. Physical timing and board-specific SDRAM geometry
remain Phase 5 work.

## Single Apple memory instance (current contract)

Owner reported all Phase 4 cases, clock/CAS profiles and fast-refresh test
passing at `f7b66e184ef64c0be896f2ced3c94a386733c563` before this address-map change. The new logical
Apple RAM layout is MAIN ($000000–$00FFFF), AUX0 ($010000–$01FFFF),
AUX1–AUX15 ($020000–$10FFFF), a total of 1088 KiB. Only the first
128 KiB is physically interleaved. The remaining 24-bit backing space is
still supported by the generic SDRAM bridge; future MMU routing determines
what is Apple-visible RAM. The VGA scan always uses MAIN/AUX0.

Replaced `text80_region2` with `aux_bank_isolation`, which checks distinct
values in all 17 banks at screen-like addresses and bank boundaries and
compares text and DHGR output before/after writes to AUX1–15. Replaced
`live_region_alt` with repeated `live_altchar` changes using the same RAM.
All other CTest names are unchanged, total 32. Random stress now includes
all 17 Apple RAM banks and raw backing addresses across four SDRAM banks.
The standalone SV address reference and bridge tests follow the new map;
legacy archived RTL is not changed. Rebuild the interactive Verilated model
as well, because the generated port list has changed.

Current single-instance baseline: owner confirmed 32/32 on devel on
2026-12-14 at 100.7 MHz, CAS 2, tREFI 7812 ns during Phase 6C-0.
Tested commit: `78430525c476f0a955c06935ab1a63a286febd76`. Other current-map clock/CAS/refresh
profiles remain to be reconfirmed at integration sign-off.
