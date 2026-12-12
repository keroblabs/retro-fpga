# SDL Block Session Log

Date: 2026-03-14
Primary README: `docs/sdl_block_readme.md`
Reference guide: `docs/sdl_block_reference.md`
Harness build guide: `docs/sdl_harness_build_guide.md`
Related review: `docs/sdl_module_code_review_2026-03-14.md`
Workspace: apple_cpld_emulator_new
Authoring context: interactive refactor/review session focused on SDL keyboard/mouse/LCD portability and API readiness.

---

## 1) Session Goals

1. Stabilize keyboard and mouse event handling in SDL path.
2. Complete mouse hook coverage (position, delta, wheel) and expose API for future consumers.
3. Eliminate packet-tag collisions between keyboard and mouse paths.
4. Improve LCD/SDL update architecture by separating event pump and present scheduling.
5. Fix framebuffer portability issues around pixel typing/macros.
6. Keep Apple IIe behavior mapping out of scope, while making APIs ready for future integration.
7. Keep a current code-review document synced with actual implementation status.

---

## 2) High-Level Outcome

Status at end of session:
- SDL keyboard pipeline is hardened and explicit about text-input lifecycle.
- SDL mouse pipeline supports absolute position, relative delta, and wheel end-to-end.
- Mouse protocol tags are isolated from keyboard tags.
- LCD update path explicitly orchestrates event pumping and present tick.
- SDL pixel format contract is fixed to RGB565 with no legacy TIMA_LINUX branching.
- Review document updated to reflect implemented state and remaining portability work.

Runtime/build status:
- Multiple full CMake builds completed successfully after each major step.
- No diagnostics errors in modified files at handoff points.

---

## 3) Chronological Change History

### Phase A — Keyboard hardening

Files touched:
- `sdl_library/sdl_input.c`
- `sdl_library/sdl_main.c`

Changes:
- Removed fragile printable-key release coupling via legacy `pending_key`/`text_key` state.
- Reworked modifier handling to derive state from SDL modifier snapshot each event.
- Added explicit text-input lifecycle calls:
  - `SDL_StartTextInput()` on SDL init
  - `SDL_StopTextInput()` on quit
- Kept printable-text path constrained to safe single-byte flow used by current input protocol.

Rationale:
- Improve deterministic behavior and remove stale state coupling between `SDL_TEXTINPUT` and key up/down events.

Validation:
- Build succeeded after change.

---

### Phase B — Mouse correctness and wheel support in SDL core

Files touched:
- `sdl_library/sdl_mouse.h`
- `sdl_library/sdl_mouse.c`
- `sdl_library/sdl_main.c`
- `sdl_library/sdl_window.h`
- `sdl_library/sdl_window.c`
- legacy SDL export header

Changes:
- Refactored mouse event entry to process full `SDL_Event` rather than mixed partial structs.
- Fixed event correctness defects:
  - persistent button state across calls
  - valid per-event payload emission (avoid invalid delta/button combos)
- Added explicit `SDL_MOUSEWHEEL` handling and dispatch path.
- Added wheel callback type and registration/send plumbing in window/API layer.

Rationale:
- Resolve previously identified safety/correctness issues and complete wheel hook support.

Validation:
- Build succeeded after change.

---

### Phase C — Input protocol cleanup and wheel propagation

Files touched:
- `drivers/drivers.h`
- `drivers/keyraw_driver.c`
- `drivers/mouse_driver.c`
- `drivers/lcd_driver.c`
- `source/input_drv.h`
- `source/input_drv.c`

Changes:
- Introduced shared input tag constants in `drivers.h`.
- Keyboard tags kept at `0x01..0x03`.
- Mouse tags moved to separate range:
  - `INPUT_TAG_MOUSE_DELTA_X 0x10`
  - `INPUT_TAG_MOUSE_DELTA_Y 0x11`
  - `INPUT_TAG_MOUSE_BUTTON  0x12`
  - `INPUT_TAG_MOUSE_WHEEL_X 0x13`
  - `INPUT_TAG_MOUSE_WHEEL_Y 0x14`
- Updated key and mouse producers/consumers to use constants (removed hardcoded packet magic values).
- Wired LCD registration for wheel callback into driver path.
- Added wheel state accessor in input driver.

Rationale:
- Remove protocol collisions and make the packet contract explicit and extensible.

Validation:
- Build succeeded after change.

---

### Phase D — Absolute mouse position API readiness

Files touched:
- `drivers/drivers.h`
- `drivers/mouse_driver.c`
- `drivers/lcd_driver.c`
- `source/input_drv.h`
- `source/input_drv.c`

Changes:
- Added absolute-position APIs in driver layer:
  - event callback for absolute position
  - bounds set/get
  - current position get
- Registered absolute mouse callback in LCD init path.
- Initialized mouse bounds from LCD dimensions.
- Added input-layer wrappers to expose absolute position and bounds for future consumers.

Rationale:
- Make API complete for future board/emulator integration without changing current Apple IIe behavior mapping.

Validation:
- Build succeeded after change.

---

### Phase E — API surface coherence update (`sdl_api_t`)

Files touched:
- legacy SDL export header

Changes:
- Updated `sdl_api_t` mouse handler entries to explicit contracts:
  - mouse position handler
  - mouse delta handler
  - mouse wheel handler

Rationale:
- Align exported type contract with implemented feature set.

Note:
- `library_entry_point()` remains declared but not implemented in this session.

---

### Phase F — Render/update orchestration cleanup

Files touched:
- `sdl_library/sdl_main.h`
- `sdl_library/sdl_main.c`
- `drivers/lcd_driver.c`

Changes:
- Introduced `sdl_pump_events()` to isolate event polling.
- Removed window-present scheduling from event pump function.
- Updated `lcd_driver_update_window()` to explicitly call:
  1) `sdl_pump_events()`
  2) `sdl_window_process()`
- Kept `sdl_event_loop()` as compatibility wrapper to `sdl_pump_events()`.

Rationale:
- Preserve abstraction boundary (main remains backend-agnostic) and separate responsibilities (events vs present).

Validation:
- Build succeeded after change.

---

### Phase G — Pixel format and macro cleanup

Files touched:
- `sdl_library/sdl_window.h`
- `drivers/lcd_driver.c`

Changes:
- Removed legacy `TIMA_LINUX` pixel-format branching.
- Fixed SDL/LCD pixel contract to RGB565:
  - `SDL_PIXEL_FORMAT = SDL_PIXELFORMAT_RGB565`
  - `PIXEL_TYPE_T = uint16_t`
- Simplified `lcd_pack_colour()` to direct RGB565 pass-through.
- Retained `PIXEL_TYPE_T` usage in buffer pointer and memory ops for type safety.

Rationale:
- Eliminate macro mismatch risk and stabilize pixel behavior across current target contract.

Validation:
- Build succeeded after change.

---

### Phase H — Review document synchronization

File touched:
- `docs/sdl_module_code_review_2026-03-14.md`

Changes:
- Continuously updated findings/verdicts to match implementation.
- Marked completed items and adjusted pending blockers.
- Reflected event-pump/present split and RGB565 fixed contract.

Rationale:
- Keep technical review as source-of-truth for current state and remaining gaps.

---

### Phase I — Reusable documentation expansion (reference + harness build plan)

Files touched:
- `docs/sdl_block_readme.md`
- `docs/sdl_block_reference.md`
- `docs/sdl_harness_build_guide.md`

Changes:
- Added a platform-agnostic SDL block reference focused on practical integration and validation semantics.
- Added a detailed harness build guide with:
  - target/source layout,
  - CMake integration options,
  - step-by-step implementation runbook,
  - pass/fail matrix,
  - portability/stress validation plan,
  - troubleshooting and continuation checklist.
- Linked documentation set so onboarding can start from README and continue through reference/build guide.

Rationale:
- Preserve session outcomes and make continuation work deterministic for future sessions.

---

## 4) Architectural Decisions Captured

1. **Do not move SDL scheduling logic to `main`**
   - Keep orchestration inside LCD/graphics boundary.
   - Main loop remains emulator/backend agnostic.

2. **Expose future APIs now, defer Apple IIe behavior mapping**
   - Implement absolute/wheel getters and hooks now.
   - Delay board-level behavioral use by explicit scope decision.

3. **Prefer explicit protocol tags over magic numbers**
   - Shared constants in `drivers.h` now define packet contract.

4. **Standardize current pixel contract to RGB565**
   - Remove legacy macro branch (`TIMA_LINUX`) and ambiguity.

---

## 5) Files Modified During Session

SDL library:
- `sdl_library/sdl_input.c`
- `sdl_library/sdl_main.h`
- `sdl_library/sdl_main.c`
- `sdl_library/sdl_mouse.h`
- `sdl_library/sdl_mouse.c`
- `sdl_library/sdl_window.h`
- `sdl_library/sdl_window.c`
- legacy SDL export header

Drivers/Input:
- `drivers/drivers.h`
- `drivers/keyraw_driver.c`
- `drivers/mouse_driver.c`
- `drivers/lcd_driver.c`
- `source/input_drv.h`
- `source/input_drv.c`

Documentation:
- `docs/sdl_module_code_review_2026-03-14.md`
- `docs/sdl_session_log_2026-03-14.md` (this file)
- `docs/sdl_block_readme.md`
- `docs/sdl_block_reference.md`
- `docs/sdl_harness_build_guide.md`

---

## 6) Remaining Work (Prioritized Next Steps)

### Priority 1 — Public API packaging completeness

1. Implement `library_entry_point()` and return fully wired `sdl_api_t` function table.
2. Ensure all exported handlers in `sdl_api_t` map to concrete internal functions.
3. Add a small API smoke test (create window, register callbacks, process loop).

### Priority 2 — Build/portability cleanup

1. Replace hardcoded SDL linkage assumptions in CMake:
   - enable `find_package(SDL2 REQUIRED)` and imported targets.
2. Verify include/link path logic on a clean environment.
3. Document minimal external dependencies for reusable SDL module extraction.

### Priority 3 — SDL module decoupling from app internals

1. Reduce direct dependency on project-specific services (`heap_mngr`, `types`) in public-facing boundaries.
2. Introduce optional allocator abstraction if reusable library output is required.

### Priority 4 — Robustness follow-ups (already identified)

1. Review and fix `sdl_window.c` lifecycle edge cases:
   - `sdl_terminate()` iteration safety
   - creation error-path cleanup completeness
   - linked-list tail consistency on delete
2. Add targeted tests/sanity checks for keyboard and mouse packet encoding/decoding.

### Priority 5 — Deferred by scope (Apple IIe behavior)

1. Decide whether/when to consume absolute/wheel values in board/input behavior.
2. If needed, define mapping strategy to Apple IIe controls without changing existing defaults.

---

## 7) Suggested Next Session Plan

1. Create `sdl_block_harness` target per `docs/sdl_harness_build_guide.md`.
2. Complete lifecycle smoke test milestones (build + run + deterministic exit/report).
3. Add callback probe tests (keyboard/mouse position/delta/wheel).
4. Implement JSON report output for CI-friendly regression tracking.
5. Continue module packaging work (`library_entry_point()` + CMake modernization).

Expected output of next session:
- SDL harness is runnable and repeatable, forming the regression gate for SDL block portability work.

---

## 8) Continuation Session (2026-03-15)

### Scope of work completed

1. Removed deprecated keyraw command/ESC generation behavior.
2. Removed deprecated mouse char-stream APIs and migrated consumers to struct/state polling.
3. Updated mouse driver architecture to event-driven updates with explicit polling flags.
4. Added mouse scale configuration API (`mouse_driver_set_scale_mul`).
5. Split portable vs host driver headers:
   - portable app-facing API: `drivers/drivers.h`
   - host SDL integration API: `drivers/drivers_sdl.h`
6. Refocused VT100 documentation toward app-facing APIs only.
7. Added host/target reference documentation and release-gate/checklist process.

### Key architectural outcomes

- Mouse updates now come only from event callbacks (`mouse_driver_event_mouse/wheel/position`).
- Application polling now uses:
  - `mouse_driver_has_movement_event()` + `mouse_driver_get_delta()/mouse_driver_get_position()`
  - `mouse_driver_has_wheel_event()` + `mouse_driver_get_wheel()`
- Movement and absolute position share one pending-event flag; wheel has its own flag.
- VT100/app-facing code no longer depends on host integration symbols.

### Main files touched in this continuation

Code:

- `drivers/drivers.h`
- `drivers/drivers_sdl.h` (new)
- `drivers/drivers.c`
- `drivers/keyraw_driver.c`
- `drivers/mouse_driver.c`
- `drivers/lcd_driver.c`
- `source/input_drv.c`

Documentation:

- `docs/vt100-module-specification.md`
- `docs/sdl_wrapper_reference.md` (new)
- `docs/driver_api_reference.md` (new, expanded as host/target manual)
- `docs/sdl_session_log_2026-03-14.md` (this file)

### Validation status

- Full CMake builds were executed repeatedly after each major refactor.
- Final status: `apple_cpld` target builds successfully.

### Next recommended actions

1. Continue SDL packaging work (`library_entry_point()` and smoke tests).
2. Add CI guardrails for portability boundary (`drivers_sdl.h` must not leak into core modules).
3. Use the new release-gate/checklist template for host→target deployment decisions.
