# Build the hosted Apple IIe emulator

The active hosted build still uses the consolidated CPLD RTL and Verilator, not the unfinished Cyclone V production port. Run these commands from the platform repository root. The historical build instructions remain in the original repository at commit 1477f776b8614d87bc676ce3c2a64f4080543b5b.

## Prerequisites

Python 3, XA assembler (`xa` on PATH), Verilator with development headers, CMake 3.16+, GNU Make, C/C++ compiler and SDL2 development files. Existing developer-specific CMake Verilator/SDL paths remain; adjust for another machine as needed.

## Generate and build

    python3 tools/generate_boot_poc.py --check
    # If assembly has changed, regenerate and recheck:
    # python3 tools/generate_boot_poc.py
    bash scripts/build-verilator-apple.sh
    cmake -S cmake -B cmake/build
    cmake --build cmake/build --parallel 4

The generator still derives Stage 0 (64 bytes at FFC0–FFFF) and Stage 1 (256 bytes at 0800–08FF) from the Apple machine-local firmware. Generated outputs stay in their relocated canonical source directories; no ROM behavior changes. The script uses the exact tracked MAX II QSF Verilog source list to produce the Vcpld_top model under rtl/build/apple_fpga/rtl_single/obj_dir. CMake only builds the hosted software; it does not invoke Verilator or regenerate ROMs.

Run from the Apple machine directory to ensure machine-local assets are used:

    (cd emulators/apple_iie && ../../cmake/build/apple_cpld)

Clean generated files only if necessary:

    rm -rf rtl/build/apple_fpga/rtl_single/obj_dir cmake/build

The standalone RTL regression scripts live in rtl/apple_fpga/verification; emulator integration and mutation tests live in emulators/apple_iie. See the [migration guide](multi-fpga-layout.md) for acceptance commands. Remote MAX II and Cyclone V flows remain separate from the host build; see [MAX II](remote-maxii-build.md) and [Cyclone V](remote-cyclonev-build.md).

## Physical hardware workflows

- [Cyclone V workflow](cyclone-v-workflow.md): remote Quartus build, artifact approval, Tray JTAG configuration and flash preservation.
- [RP2040 workflow](rp2040-workflow.md): standalone Pico SDK build, Tray SWD loading and timer bring-up.
