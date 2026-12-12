# SDL Block Reference Guide

Date: 2026-03-14
Audience: emulator/platform integrators
Scope: practical usage reference for the SDL block, independent of any specific emulator core.

Related docs:
- `docs/sdl_block_readme.md`
- `docs/sdl_harness_build_guide.md`
- `docs/sdl_module_code_review_2026-03-14.md`
- `docs/sdl_session_log_2026-03-14.md`

---

## 1) What this document is

This is the implementation-facing reference for integrating and validating the SDL block in a new emulator platform.

Goals:
1. Show the minimal integration contract.
2. Define expected runtime behavior.
3. Provide a concrete, repeatable test harness plan.
4. Establish pass/fail criteria for portability and usability.

Non-goals:
- Defining emulator-specific input mapping policy.
- Defining emulator-specific timing semantics.

---

## 2) SDL Block Contract (Current)

### Core runtime
- `sdl_init()` initializes SDL video and starts text input.
- `sdl_pump_events()` processes SDL event queue and dispatches callbacks.
- `sdl_window_process()` performs presentation tick for registered windows.
- `sdl_is_running()` reports loop/quit state.

### Input callbacks available
- keyboard events
- mouse absolute position events
- mouse relative delta events
- mouse wheel events

### Framebuffer contract
- SDL pixel format is RGB565.
- `PIXEL_TYPE_T` is `uint16_t`.
- Window buffer returned by `sdl_get_buffer()` is written in RGB565-compatible pixels.

### Input packet tags
Use shared constants in `drivers/drivers.h`:
- keyboard: `INPUT_TAG_KEY_SPECIAL_KEYS`, `INPUT_TAG_KEYDOWN`, `INPUT_TAG_KEYUP`
- mouse: `INPUT_TAG_MOUSE_DELTA_X`, `INPUT_TAG_MOUSE_DELTA_Y`, `INPUT_TAG_MOUSE_BUTTON`, `INPUT_TAG_MOUSE_WHEEL_X`, `INPUT_TAG_MOUSE_WHEEL_Y`

Do not hardcode literal tag values in new integrations.

---

## 3) Integration Pattern (Platform-Agnostic)

### Initialization phase
1. Initialize platform runtime.
2. Initialize graphics/LCD driver (creates SDL window + buffer).
3. Register keyboard/mouse callbacks.
4. Initialize input decode layer.

### Main loop phase
Recommended loop ordering:
1. `graphics_process()` (which drives `lcd_driver_update_window()`)
2. emulator execution step(s)
3. `input_drv_process()`
4. any additional controller/process tasks

### Display update boundary
`lcd_driver_update_window()` should orchestrate:
1. `sdl_pump_events()`
2. `sdl_window_process()`

This keeps SDL orchestration out of emulator main logic.

### Shutdown phase
1. stop loop when `sdl_is_running()` becomes false
2. destroy window/resources
3. deinitialize platform subsystems

---

## 4) Reference Harness Design

Create a standalone harness target (for example: `sdl_block_harness`) with no dependency on emulator internals.

### Harness responsibilities
1. start SDL block and create one test window
2. draw deterministic test patterns to framebuffer
3. collect callback counters and last event payloads
4. run scripted frame loop for fixed duration
5. report pass/fail summary

### Harness modules
- `harness_main.c`: lifecycle + fixed-timestep loop
- `harness_input.c`: callback registration and event capture
- `harness_render.c`: framebuffer pattern generation and scroll tests
- `harness_assert.c`: pass/fail checks and summary output

### Callback probes
Track:
- key down/up count
- last key payload and modifier mask
- mouse position event count + last x/y/z
- mouse delta event count + last dx/dy/button
- mouse wheel event count + last wx/wy

---

## 5) Harness Test Matrix

### A. Lifecycle tests
1. init -> create window -> pump/present -> quit -> terminate
2. repeat startup/shutdown for N cycles (e.g., 10)

Pass criteria:
- no crash
- no stuck state (`sdl_is_running` transitions correctly)

### B. Event routing tests
1. inject keyboard input and verify callback increments
2. move mouse and verify position + delta callbacks
3. wheel input and verify wheel callbacks

Pass criteria:
- each event class reaches registered callback
- payload values remain in expected ranges

### C. Framebuffer tests
1. clear, solid fill, checkerboard pattern
2. horizontal/vertical gradients
3. scroll operation verification

Pass criteria:
- no out-of-bounds behavior
- visual/manual confirmation or hash-based buffer checks

### D. Robustness tests
1. high-frequency event pumping
2. extended idle run with periodic present
3. mixed input while rendering

Pass criteria:
- stable counters
- no deadlocks/crashes

### E. Portability smoke tests
Run harness on each target environment (e.g., Linux desktop baseline, additional CI runners when available).

Pass criteria:
- same lifecycle and callback behavior
- no platform-specific compile hacks in harness logic

---

## 6) Suggested Harness CLI

Example options:
- `--duration-ms <n>`
- `--fps <n>` (present pacing target)
- `--headless <0|1>` (future extension)
- `--report-json <path>`

Example output summary:
- runtime ms
- frames presented
- key events count
- mouse position/delta/wheel counts
- pass/fail per test block

---

## 7) Portability Checklist for New Emulator Platforms

- [ ] Integrate SDL block without introducing emulator-core dependencies into SDL layer.
- [ ] Keep RGB565 framebuffer assumption explicit.
- [ ] Use shared input tag constants only.
- [ ] Keep event-pump/present orchestration at graphics/LCD boundary.
- [ ] Validate callbacks with harness before wiring emulator-specific mappings.
- [ ] Document platform-specific mapping policy outside SDL block.

---

## 8) Known Remaining Work (Outside This Reference)

1. Implement `library_entry_point()` for module-style API export.
2. Modernize CMake linkage with `find_package(SDL2 REQUIRED)` and imported targets.
3. Optional decoupling of SDL layer from project-local allocators/types for standalone packaging.
4. Follow-up lifecycle hardening in `sdl_window.c` error/terminate edge paths.

---

## 9) Recommended Next Action

Before integrating into another emulator platform, implement and run the harness first.

Why:
- it validates SDL block behavior independently,
- shortens bring-up time,
- reduces ambiguity between SDL-layer faults and emulator-core faults.
