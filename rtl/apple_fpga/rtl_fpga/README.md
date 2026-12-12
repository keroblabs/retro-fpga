# Apple FPGA production RTL — video/memory baseline

Imported from `rtl_verilog_dev` at `1579a99a59ef2faf410a2ae6d9af07a7b4ec6b33`. The
first production subsystem is `apple_vga/apple_vga_memory.v`. Keep the
original development RTL and its SoC as reference; this tree does not depend
on them for elaboration or synthesis.

- `apple_vga/`: VGA timing, fetching, line buffering, RGB and character conversion.
- `sdram/`: CPU/video bridge, physical address shuffle, controller and reference constraints.
- `cache/`: instruction/data cache implementation.
- `p_memory/`: inferred synchronous RAM and ROM primitives.

The Apple MMU, soft switches, CPU, IOMEM and boot firmware are deliberately
not imported in this step. The wrapper expects a translated 24-bit CPU
byte address and active-low SDRAM select. Video generates its own physical
address. The copied functional RTL is unchanged except for the portable
default character-ROM filename (`./charmap.hex`); the model build passes
the absolute path of the character ROM in the current checkout.
No placeholder boot ROM is needed by this subsystem.

## Build and run the standalone SDL verification

From the repository root:

```sh
bash rtl/apple_fpga/rtl_fpga/apple_vga/build.sh apple_vga_memory.v
cmake -S rtl/apple_fpga/rtl_verilog_dev/verification \
      -B rtl/apple_fpga/rtl_verilog_dev/verification/build
cmake --build rtl/apple_fpga/rtl_verilog_dev/verification/build --parallel 4
./rtl/apple_fpga/rtl_verilog_dev/verification/build/verification
```

The historical C++ harness stays in `rtl_verilog_dev/verification` for
now, but CMake links only the model generated in `rtl_fpga/apple_vga/obj_dir`.
It explicitly drives `cpu_sdram_n=0`. The expected manual result is character
'1' in the first cell of text page 1. Rebuild the RTL after RTL or ROM changes.
Use a clean CMake build directory if moving a checkout; a custom Verilator
installation can be selected with VERILATOR_ROOT / VERILATOR_BIN and
`-DVERILATOR_ROOT=...` for CMake.

## Regression commands

```sh
bash rtl/apple_fpga/rtl_fpga/apple_vga/verify.sh
bash rtl/apple_fpga/rtl_fpga/apple_vga/tests/run_vga_tests.sh
bash rtl/apple_fpga/rtl_fpga/sdram/tests/run_sdram_tests.sh
bash rtl/apple_fpga/rtl_fpga/cache/tests/run_cache_tests.sh
bash rtl/apple_fpga/rtl_fpga/p_memory/tests/run_pram_tests.sh
bash rtl/apple_fpga/rtl_verilog_dev/verification/tests/run_cpu_bus_tests.sh
```

The VGA observer unit test and host CPU-bus regression still use the C++
verification harness in the development tree, not its RTL. When archiving
that tree, retain/relocate the harness and update those test references.
The copied design documents and verification report describe the historical
baseline; their original paths and results are not new verification of this
migration. Board-specific SDRAM adaptation, Quartus fitting/timing and the
CPLD MMU/IOMEM integration are explicitly outside this starting point.
