# SDL Harness Build Guide (Detailed)

Date: 2026-03-14
Purpose: provide a complete, restart-safe implementation plan to build and maintain a standalone SDL block test harness.

Related docs:
- `docs/sdl_block_readme.md`
- `docs/sdl_block_reference.md`
- `docs/sdl_module_code_review_2026-03-14.md`
- `docs/sdl_session_log_2026-03-14.md`

---

## 1) Scope and Intent

This guide describes **how to build** a dedicated harness target (`sdl_block_harness`) that validates the SDL block independently from emulator-core behavior.

The harness must validate:
1. lifecycle stability,
2. callback routing consistency,
3. RGB565 framebuffer operations,
4. event-pump/present orchestration,
5. portability assumptions.

This guide is intentionally platform-agnostic with Linux desktop as baseline implementation target.

---

## 2) Current Baseline Constraints (From Existing Project)

Before starting, align with current project realities:

1. SDL block uses RGB565 fixed contract:
   - `SDL_PIXEL_FORMAT = SDL_PIXELFORMAT_RGB565`
   - `PIXEL_TYPE_T = uint16_t`

2. Event/present split is explicit:
   - `sdl_pump_events()` for queue processing
   - `sdl_window_process()` for present tick

3. CMake is currently monolithic and includes emulator + RTL coupling:
   - hardcoded SDL linkage paths
   - custom RTL build dependencies

Harness objective is to avoid RTL dependency and run SDL-only validation path.

---

## 3) Deliverables Checklist

At completion, repository should contain:

1. Harness source files (new folder):
   - `harness/sdl_block/harness_main.c`
   - `harness/sdl_block/harness_input.c`
   - `harness/sdl_block/harness_input.h`
   - `harness/sdl_block/harness_render.c`
   - `harness/sdl_block/harness_render.h`
   - `harness/sdl_block/harness_assert.c`
   - `harness/sdl_block/harness_assert.h`
   - `harness/sdl_block/harness_report.c`
   - `harness/sdl_block/harness_report.h`

2. Harness build integration:
   - either separate `cmake/CMakeLists_harness.txt` included by main CMake,
   - or isolated top-level `harness/CMakeLists.txt` with standalone configure.

3. Executable target:
   - `sdl_block_harness`

4. Documentation outputs:
   - this guide maintained,
   - short runbook section in `docs/sdl_block_reference.md` linked to harness commands.

---

## 4) Recommended Directory Layout

Use this exact structure to keep separation clear:

- `harness/sdl_block/`
  - `harness_main.c`
  - `harness_input.c/.h`
  - `harness_render.c/.h`
  - `harness_assert.c/.h`
  - `harness_report.c/.h`

Optional:
- `harness/sdl_block/test_vectors/`
  - scripted event scenarios and expected report snapshots

Rationale:
- keeps harness independent from emulator/onboard modules,
- allows future CI target-specific invocation.

---

## 5) Build Strategy Options

### Option A (preferred for clean portability): standalone harness configure

Create `harness/CMakeLists.txt` that builds only:
- `sdl_library/*.c`
- minimal driver/input pieces needed for callback and buffer tests
- harness source files

Pros:
- no RTL dependencies,
- faster build/test iteration,
- reusable outside current emulator tree.

### Option B: integrated target in existing `cmake/CMakeLists.txt`

Add `add_executable(sdl_block_harness ...)` to existing file and exclude RTL-dependent files.

Pros:
- least initial file movement.

Cons:
- harder to keep harness decoupled from current build assumptions.

Recommendation:
- start with Option B for quick bring-up,
- migrate to Option A once stable.

---

## 6) Exact Source Inclusion Guidance

For initial harness executable, include at minimum:

### Required SDL block files
- `sdl_library/sdl_input.c`
- `sdl_library/sdl_main.c`
- `sdl_library/sdl_mouse.c`
- `sdl_library/sdl_window.c`

### Required support files (minimal)
- `system/heap_mngr.c` (if still required by `sdl_window.c`)
- `framework/buffer.c` (if driver/input decode tests use packet paths)

### Optional depending on test depth
- `drivers/mouse_driver.c`
- `drivers/keyraw_driver.c`
- `source/input_drv.c`

If dependency graph becomes too broad, add harness-local stubs for non-SDL concerns and test SDL callback routing directly.

---

## 7) CMake Implementation Blueprint

### 7.1 Minimum target skeleton

For harness target, ensure:
1. include directories for SDL and local headers,
2. compile definitions for screen size:
   - `_USE_SCREEN_WIDTH`
   - `_USE_SCREEN_HEIGHT`
3. link libraries:
   - `SDL2`
   - `m`
   - `dl`

### 7.2 Target separation rules

- Do not attach RTL build custom targets (`build_rtl_*`) as dependencies.
- Do not include emulator board/cpu modules in harness target.
- Keep harness compile warnings enabled and isolated.

### 7.3 Migration-ready SDL linking

When modernizing:
- use `find_package(SDL2 REQUIRED)`
- link imported SDL target instead of hardcoded `link_directories` path

---

## 8) Harness Runtime Architecture

### 8.1 Main loop responsibilities (`harness_main.c`)

1. parse CLI options (duration, fps target, report output).
2. initialize SDL block + test window.
3. register callback probes.
4. run fixed-timestep loop:
   - pump events
   - run rendering pattern step
   - present window
   - execute assertions at checkpoints
5. write final report.
6. teardown.

### 8.2 Input probe module (`harness_input.c`)

Maintain counters and last payload for:
- key events
- mouse absolute position
- mouse delta
- mouse wheel

Expose getters for assertion module.

### 8.3 Render module (`harness_render.c`)

Implement deterministic patterns:
- full-screen clear colors,
- checkerboard,
- gradient,
- scrolling region.

Use explicit frame numbers to make results reproducible.

### 8.4 Assertion module (`harness_assert.c`)

Implement checks:
- lifecycle state transitions valid,
- callbacks invoked as expected,
- buffer writes within bounds,
- frame count and pacing sanity.

Output pass/fail with reason codes.

### 8.5 Reporting module (`harness_report.c`)

Produce:
- human-readable summary to stdout,
- optional JSON file for CI ingestion.

Suggested report fields:
- start/end timestamp,
- duration ms,
- frames presented,
- event counters,
- assertion results,
- final status.

---

## 9) Detailed Build Steps (Operator Runbook)

### Step 1 — Create files and CMake target
1. create folder structure in `harness/sdl_block/`.
2. add source stubs with compile-only placeholders.
3. add harness target in chosen CMake path.

Exit criteria:
- `sdl_block_harness` builds and runs with empty loop.

### Step 2 — Add lifecycle smoke test
1. initialize SDL,
2. create window,
3. run loop for N seconds,
4. close cleanly.

Exit criteria:
- no crash/hang,
- clean exit status.

### Step 3 — Add callback probes
1. register keyboard/mouse callbacks,
2. collect counters/payload snapshots,
3. print summary at exit.

Exit criteria:
- callback counters change when input is provided.

### Step 4 — Add framebuffer pattern tests
1. write deterministic patterns,
2. call present path repeatedly,
3. optionally capture hash of test rectangles.

Exit criteria:
- no bounds/assert failures,
- stable repeatable result.

### Step 5 — Add JSON report and pass/fail matrix
1. implement assertions per test block,
2. serialize report,
3. set process exit code based on aggregate status.

Exit criteria:
- machine-readable result available for CI.

---

## 10) Pass/Fail Criteria (Must-Have)

Harness is acceptable when all are true:

1. Lifecycle test passes for one run and repeated runs.
2. Keyboard callback path receives events.
3. Mouse absolute/delta/wheel callbacks receive events.
4. No memory access errors in framebuffer write/scroll routines.
5. Event pump and present remain decoupled and both exercised every cycle.
6. Build works without RTL dependencies in harness target.

---

## 11) Portability Validation Plan

For each target environment:
1. configure and build harness only.
2. run short test (`--duration-ms 5000`).
3. run stress test (`--duration-ms 30000`).
4. archive JSON results.

Minimum environments:
- Linux desktop (baseline).

Expansion:
- additional Linux distros,
- macOS,
- Windows (if SDL and toolchain support added).

---

## 12) Troubleshooting Guide

### Issue A: SDL window opens but no callbacks
Checklist:
1. confirm callbacks registered on valid window id.
2. confirm event loop calls `sdl_pump_events()` every cycle.
3. ensure window has focus when testing keyboard input.

### Issue B: rendering visible but flickers/stutters
Checklist:
1. verify present pacing (`sdl_window_process`) frequency.
2. ensure no double-present from another path.
3. inspect loop timing and lock contention.

### Issue C: build links fail for SDL
Checklist:
1. verify SDL2 include and lib paths.
2. if using legacy CMake, validate `link_directories` path exists.
3. migrate to `find_package(SDL2 REQUIRED)` as soon as possible.

### Issue D: harness drags in emulator dependencies
Checklist:
1. remove board/cpu modules from harness target.
2. replace heavy dependencies with harness-local stubs.
3. keep harness compile unit list minimal.

---

## 13) Continuation Plan for Next Session

1. Choose build strategy (Option A/B) and create harness target.
2. Implement skeleton files with compile-only stubs.
3. Reach Step 2 lifecycle smoke-test completion.
4. Commit report format contract (`stdout` + JSON).

Definition of done for next session:
- `sdl_block_harness` target compiles,
- runs lifecycle loop,
- emits structured summary,
- exits with deterministic status code.

---

## 14) Notes for Maintainers

- Keep this guide updated whenever harness source layout or pass/fail criteria change.
- Prefer additive evolution (new test blocks) over rewriting baseline checks.
- Treat this harness as release gate for SDL block portability.
