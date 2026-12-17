# Cyclone V remote build and Tray programming

Fedora Cups terminology: a Cup is a VM; the Tray is the physical Fedora host. The development Cup (devel) owns sources and functional verification. The synthesis Cup (devel-rtl) owns Quartus. The Tray owns the DAOKAI FT232H and physical tests. Tray initiates SSH/SCP to Cups using its existing keys; no Cup-to-Tray SSH, USB passthrough, IOMMU change or host-side Quartus is required. Existing MAX II scripts are unchanged.

For the complete operator procedure, see [Cyclone V workflow](cyclone-v-workflow.md). The existing flash-mode documentation below describes experimental capability only; the owner has directed SRAM-only development until an approved working Apple IIe release.

## Build

On devel: `bash scripts/build-cyclonev.sh led_test DEVICE`, replacing DEVICE with the confirmed Quartus device name (for example 5CEFA5F23I7 if that is the fitted grade). The A5 IDCODE does not identify the speed grade; board silk says A7, so verify chip marking and Quartus device selector before building. QSF pins M9, V19 and T20 are from the existing schematic-derived pin map; confirm board revision/pins and I/O standards before programming.

The driver pushes working-tree files into a unique remote workspace via SSH/rsync. It includes tracked paths under the selected quartus/cyclonev/PROJECT, rtl/board_tests, rtl/apple_fpga/rtl_fpga and rtl/apple_fpga/rtl_single (plus rtl/apple_fpga/rtl_verilog_dev/65C816 for apple_iie). It also includes untracked HDL files explicitly named by literal, relative `VERILOG_FILE`, `SYSTEMVERILOG_FILE` or `VHDL_FILE` assignments in the selected QSF, within those same roots. Missing dependencies fail locally before SSH; ignored untracked files and unrelated untracked outputs are not sent. Keep other build inputs tracked, and add new HDL files to Git before sharing the project. QPF/QSF/SDC share the PROJECT basename. The exact device line may use __DEVICE__ as a placeholder, replaced only on the remote copy. Only the A5 F23 target is currently accepted. No device guess is made.

For the Phase 7 Apple IIe first fit use `bash scripts/build-cyclonev.sh apple_iie 5CEFA5F23I7` (owner verified fitted marking 5CEFA5F23I7N). See [project README](../quartus/cyclonev/apple_iie/README.md).

Map, fit, assembler, STA, then quartus_cpf --option=bitstream_compression=off -c input.sof output.rbf. See [upstream Intel notes](https://trabucayre.github.io/openFPGALoader/vendors/intel.html). The same RBF is the candidate flash image, not yet qualified for this board. Reports, effective QSF, logs, source hashes, SOF and program.rbf with SHA-256 are pulled back to ignored rtl/build/rtl-cyclonev/. Remote artifacts are retained at the unique path printed on success. BUILD_SUCCESS means tools completed and RBF exists, not timing closure or electrical approval. Review reports and pin assignments.

## Tray

Install only the standalone scripts/program-cyclonev.sh on the Tray (copy from devel using Tray-initiated SCP, or a local Git checkout). Default SSH alias devel-rtl, override RTL_BUILD_HOST when needed. Use the exact printed absolute remote artifact directory; no latest image or automatic programming.

    bash program-cyclonev.sh --detect
    bash program-cyclonev.sh --sram /home/USER/rtl-build/src/cyclonev.ABC123/artifacts

The script downloads the marker, checksum and RBF through passwordless SCP, verifies integrity and checks the single expected JTAG IDCODE before loading. Logs and images remain in unique directories in ~/fpga-programming (FPGA_PROGRAM_DIR override). Default 6 MHz; FPGA_JTAG_FREQ=30000000 is available after programming qualification. No sudo required for the tested adapter.

Observe LED1 ~0.745 Hz and LED2 ~1.49 Hz; cold power cycle should restore prior flash configuration. Only after pin/timing review, successful volatile test, known-good recovery backup and verification of AS x1 straps, deliberately run:

    bash program-cyclonev.sh --flash /home/USER/rtl-build/src/cyclonev.ABC123/artifacts --confirm-flash

This is experimental until physical flash write/verify and standalone cold boot pass. It changes configuration flash at the default offset zero using openFPGALoader -f --verify. The flag is explicit owner confirmation of prerequisites; the script does not inspect the backup or approve timing. No automatic erase, restoration or protection changes are requested. Do not use on an unknown flash partition layout. The existing original dump is raw flash data, not an RBF; never rename it to .rbf for recovery.

## Tests

    bash -n scripts/build-cyclonev.sh
    bash -n scripts/remote-fit-cyclonev.sh
    bash -n scripts/program-cyclonev.sh
    bash tests/test_remote_cyclonev_build.sh
    bash tests/test_program_cyclonev.sh

Mock tests cover QSF dependency transfer and local rejection, remote conversion, and Tray pull/checksum/detection/mode/error handling. They do not exercise real SSH, Quartus, electrical behavior, or flash. Validate the full end-to-end build on the Cups and Tray and retain real logs. The imported rtl/apple_fpga/rtl_archive is reference-only; new production RTL goes in rtl/apple_fpga/rtl_fpga. The independent rtl/board_tests directory hosts board diagnostics. The synthesis Cup SSH alias remains devel-rtl.
