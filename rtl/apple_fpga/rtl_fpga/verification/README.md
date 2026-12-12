# Apple VGA/memory — headless frame verification

This project is separate from the interactive SDL verification. It builds a
fresh Verilated **production** `apple_vga_memory` using only the RTL in
`rtl_fpga`. No CPU core or Apple MMU is instantiated. The CPU-bus, pin-level
SDRAM and VGA capture models and their small C support library in `harness/`
are unmodified copies from the working standalone verification at
`3332d6e8cd5116a4ad4becf91479351229779a0e`. They are local to this suite so it survives archiving
`rtl_verilog_dev`. The original interactive project is not changed.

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
  and region 2.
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
