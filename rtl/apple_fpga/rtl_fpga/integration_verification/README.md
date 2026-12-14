# Apple FPGA integrated verification — Phase 6C

See [the approved integration plan](../INTEGRATION_VERIFICATION.md).
This first gate (6C-0) elaborates one production apple_fpga_core model
containing both accepted subsystems, with the real SDRAM and VGA pins.
Neither standalone project nor its RTL has been modified.

## Run

From rtl/apple_fpga/rtl_fpga:

```sh
unset VERILATOR_BIN
systemd-run --user --scope -p MemoryMax=2G -p TasksMax=64 \
    bash integration_verification/run_phase6c.sh
```

Default run: 60 apple_system cases per frequency, 32 current VGA cases
at 100.7 MHz/CAS 2, then one new wiring/reset smoke per frequency.
Use --integration-only for the two new smoke executions once the
standalone baselines are recorded. Each profile has its own build tree.
One build job; no SDL or external CPU RTL.

## Phase 6C-0 wiring/reset smoke

The wrapper connects every system/memory port directly; it does not
generate phase enables, remap the memory address or synthesize responses.
CMake copies the canonical SDRAM/VGA pin model sources into its build
directory and compiles them against a minimal Vapple_fpga_core adapter.
The deterministic scheduler processes external SDRAM pins before the
master edge, then evaluates the same generated model. The existing VGA
capture is advanced at the same settled pixel-enable point; an independent
observer checks full raster counts. RAM's initial A0 fill is the existing
functional model initialization, not an Apple ROM or screen fixture.

The CPU stimulus holds a neutral C0F0 read across initialisation and
normal physical bus slots. It checks real ready handoff, 96/48-edge
cadence, high/low widths, exact local completion on qualified rises,
no completion in the partial startup phase, no halt/IO side effects,
no unsolicited SDRAM writes, physical refresh gaps/CAS, real SDRAM
read activity and one full VGA raster without sticky errors.

This is deliberately not the full 6C-1 transaction harness. CPU
read/write requests, PROM accesses, SPI scheduling, logical/physical
memory scoreboards and pixel comparisons follow the staged plan;
no temporary C++ translation or memory response model is introduced.
Actual CPU RTL and physical board timing remain outside this gate.

Acceptance pending devel. Expected 154 test executions for the default
run (120 + 32 + 2); the new wrapper has not been elaborated or simulated
in the authoring environment.
