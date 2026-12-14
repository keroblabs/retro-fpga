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
at 100.7 MHz/CAS 2, then all integrated cases per frequency (currently four).
Use --integration-only for the integrated cases once the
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

## Phase 6C-0 acceptance

Owner confirmed all 154 executions passed on devel on 2026-12-14:
60/60 system tests at both clocks, 32/32 video tests at the default
100.7 MHz/CAS 2/tREFI 7812 ns profile and 1/1 integration smoke at
both clocks with CAS 2/tREFI 7812 ns. Tested commit: `78430525c476f0a955c06935ab1a63a286febd76`.
No corrections were reported. This accepts the wiring/reset scope,
not full memory/DMA/video functional integration. Next: 6C-1.

## Phase 6C-1 — real CPU transaction timing

Three additional cases use the existing accepted MMU/IOU reference sources
and the actual generated CPU phase/ready/response pins. The driver stages
requests in low phase, waits for the real rise, holds through the real
fall and demands exactly one completion strictly before falling capture.
It checks read validity and retention, local and PROM completion offsets,
and IO side effects only at fall. The physical SDRAM observer independently
reconstructs addresses from ACTIVE/READ/WRITE commands and DQM lanes;
logical expectations never drive the DUT or the canonical pin model.

| Case | Scope |
| --- | --- |
| startup_prom | All 256 PROM bytes, FF00 reset vector, C046 read/write handoff to cold/hot real backing ROM |
| local_io | Speaker/cassette/annunciators, MMU/IOU status, C019 at real rise, complete raster during local accesses |
| memory_bus | Cold/hot cache fills, MAIN/AUX0 lanes and neighbours, physical writes, CPU data/instruction coherence and index conflict |

The original wiring_reset case is retained. Run the existing script with
--integration-only for four cases per clock (eight executions), or run
without arguments for 160 executions including standalone baselines.
Phase 6C-1 compilation and execution pending devel. No production RTL
changes. Full DMA/SPI and all-bank coverage follow in 6C-2.
