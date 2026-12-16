# Multi-FPGA platform — layout and migration acceptance

Source baseline: apple_cpld_emulator cyclonev-main at 1477f776b8614d87bc676ce3c2a64f4080543b5b. Owner direction 2026-12-11: prepare a separate multi-project repository, keep all embedded RP2040/RP2350 firmware in timaos_v45, separate machine-local hosted tools and applications from shared host components and actual RTL. The name emulators is retained for now even though the directory includes compilers, images and target firmware. The owner will create the new repository. Do not merge this staging branch into the original product branches automatically.

**2026-12-11 — owner plan update:** The permanent repository is `keroblabs/retro-fpga`. The initial requirement to put all embedded firmware under `timaos_v45` is superseded: native Pico SDK firmware lives under `rp2040/` and proceeds independently of TimaOS v4.5. TimaOS remains a parallel development track. Keep FPGA protocols independent of the operating system. The initial firmware branch is `multi-fpga-rp2040-work`; no changes to the concurrent `multi-fpga-tima-0001` work. See [standalone firmware build](../rp2040/README.md).

## Directory ownership

| Former path | New path |
| --- | --- |
| rtl_single | rtl/apple_fpga/rtl_single |
| rtl_fpga | rtl/apple_fpga/rtl_archive |
| rtl_IOU, rtl_MMU, rtl_IOU_MMU_TB | rtl/apple_fpga/(same basenames) |
| devel-rtl/led_test | rtl/board_tests/led_test |
| standalone RTL probes and tests in tests/ | rtl/apple_fpga/verification |
| emulator-linked EM-0001 probes and mutation scripts | emulators/apple_iie/verification |
| cpld, emulator, source, images, firmware, xa_embedded | emulators/apple_iie/(same basenames) |
| system, framework, drivers, graphics, sdl_library | host_common/(same basenames) |
| new production RTL | rtl/apple_fpga/rtl_fpga (reserved) |
| portable embedded OS development | timaos_v45 |
| standalone native RP2040 firmware | rp2040 |
| Apple applications | emulators/apple_iie/applications (reserved) |

Keep original RTL module content unchanged. The imported FPGA code is archival reference, not the new production top. Existing split IOU/MMU verification remains adjacent to its legacy RTL; only the previously root-level hardware tests move to the consolidated verification folder. Emulator integration verification remains in emulator/onboard/verification within the Apple machine directory. Build infrastructure mocks and ticket-provenance checks remain in root tests. Historical documentation and reports remain byte-for-byte except living build guides and the explicitly appended migration note; historical paths describe their original baseline and may not resolve in this tree.

## Builds and data

Host CMake outputs: cmake/build (or root build for existing custom local configurations); FPGA outputs: rtl/build/apple_fpga/rtl_single/obj_dir and rtl/build/rtl-{cpld,maxii,cyclonev}. Remote isolated workspace convention remains ~/rtl-build/src on devel-rtl; remote artifact paths and standalone Tray programmer are unchanged. Quartus projects remain root quartus/. No new FPGA flash write is authorized. The Tray initiates SCP to Cups and keeps the original flash backup.

The current Cyclone V LED project lives in rtl/board_tests, because it tests the common platform, not Apple functionality. Its QSF path and source transfer have been updated. Future FPGA projects need explicit project-specific RTL input selection; do not assume the current Apple-only transfer list is a general multi-core build system.

## Local-only files

Git migration covers tracked files only. The original gitignored rtl/ tree, local rtl_uart/ directory, ignored disk images, local drivers/keypad_driver.c, generated build data, local configuration and uncommitted changes cannot be inferred from the remote Git tree. Preserve them in the old checkout. Inspect and deliberately move any required sources/assets before new-repository acceptance. Do not copy generated object directories or overwrite historical evidence. Use a separate worktree or checkout rather than switching the existing dirty development checkout, especially because the old ignored rtl directory may collide with the new tracked directory.

## Acceptance on devel (pending)

    bash tests/test_remote_build.sh
    bash tests/test_remote_maxii_build.sh
    bash tests/test_remote_cyclonev_build.sh
    bash tests/test_program_cyclonev.sh
    python3 tests/test_ticket_provenance.py
    python3 tools/generate_boot_poc.py --check
    bash scripts/build-verilator-apple.sh
    cmake -S cmake -B cmake/build
    cmake --build cmake/build --parallel 4
    bash emulators/apple_iie/emulator/onboard/verification/run_tests.sh
    bash scripts/build-maxii.sh epm570
    bash scripts/build-cyclonev.sh led_test 5CEFA5F23I7

Review fit/timing and pins, then use the printed remote path on the Tray with program-cyclonev.sh --sram only. Verify the LED sequence again. The previous successful physical LED build is pre-migration evidence, not a test of the new directory layout. Review any regenerated verification reports; don't overwrite accepted historical evidence unintentionally. The original repository remains a fallback. No actual remote compiler, Verilator regression or hardware test has been run as part of this staging change.

After acceptance, create the separate repository and push the accepted migration branch to its main, preserving history unless the owner chooses a new root. No need to change the original project's remote or branches.
