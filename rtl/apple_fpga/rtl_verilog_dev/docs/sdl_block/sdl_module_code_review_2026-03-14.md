# SDL Module Code Review (Keyboard/Mouse Hooks, LCD Linkage, Portability)

Date: 2026-03-14
Primary README: `docs/sdl_block_readme.md`
Reference guide: `docs/sdl_block_reference.md`
Related log: `docs/sdl_session_log_2026-03-14.md`
Scope reviewed:
- `sdl_library/` (`sdl_main.c`, `sdl_input.c`, `sdl_mouse.c`, `sdl_window.c`, headers)
- `drivers/` (`lcd_driver.c`, `keyraw_driver.c`, `mouse_driver.c`)
- integration points in `graphics/graphics.c`, `source/input_drv.c`, `cmake/CMakeLists.txt`

---

## Executive Summary

The SDL integration is now **functionally complete for keyboard and mouse hooks**, with remaining work focused on portability and public API packaging.

- Keyboard hook pipeline is connected and text input lifecycle is explicit.
- Mouse **position**, **delta**, and **wheel** hooks are all implemented and wired through SDL/LCD/driver/input layers.
- Mouse event correctness issues in `sdl_mouse.c` were addressed (persistent button state and per-event valid payload emission).
- Mouse input tags are separated from keyboard tags to avoid protocol collisions.
- LCD framebuffer contract is now fixed to RGB565 (`PIXEL_TYPE_T` = `uint16_t`) with no legacy `TIMA_LINUX` branching.
- Portability/API packaging concerns remain (notably CMake SDL linkage, `library_entry_point()` packaging, and SDL module decoupling).

Overall status: **Solid and functionally complete SDL block at runtime**, with remaining work focused on packaging/portability cleanup for reusable-module distribution.

---

## 1) Keyboard Hook Review

### Current flow
1. SDL event loop (`sdl_main.c`) dispatches:
   - `SDL_TEXTINPUT` -> `sdl_text_input_event(...)`
   - `SDL_KEYDOWN/SDL_KEYUP` -> `sdl_keypad_down_event(...)`
2. `sdl_input.c` translates SDL key symbols and emits unified events via:
   - `sdl_send_key_event(windowId, key_code, control_key, state)`
3. `sdl_window.c` routes to registered `key_handler`.
4. `lcd_driver_init()` registers `keypad_driver_event_key`.
5. `keyraw_driver.c` stores encoded key/control messages.
6. `source/input_drv.c` decodes and feeds emulator keyboard logic.

### Findings
- ✅ Hook is connected end-to-end and consumed by app logic.
- ✅ Modifier state now reflects SDL global modifier state per event.
- ✅ Fragile `pending_key`/`text_key` coupling was removed.
- ✅ Explicit `SDL_StartTextInput()`/`SDL_StopTextInput()` lifecycle is now present.

### Verdict (keyboard)
**Implemented and significantly hardened** for predictable behavior.

---

## 2) Mouse Hook Review (Position, Delta, Wheel)

### Current flow
1. SDL event loop dispatches mouse events to `sdl_mouse_event(...)`.
2. `sdl_mouse_event` emits:
   - `sdl_send_mouse_event(...)` (absolute position)
   - `sdl_send_mouse_delta_event(...)` (relative delta)
  - `sdl_send_mouse_wheel_event(...)` (wheel)
3. `lcd_driver_init()` registers position, delta, and wheel handlers.
4. Driver hooks encode delta/button/wheel packets; absolute position is stored via dedicated API.
5. `input_drv` decodes delta/button/wheel and exposes absolute position and bounds getters for future board integration.

### Findings
- ✅ Mouse **delta** path is connected and consumed.
- ✅ Mouse **position hook** is registered and available.
- ✅ Mouse **wheel hook** is implemented end-to-end.
- ✅ `sdl_mouse.c` correctness defects were fixed.
- ✅ Absolute position boundaries API is available and initialized from LCD dimensions.

### Verdict (mouse)
**Position/delta/wheel hooks are implemented and API-ready**.

---

## 3) LCD Driver <-> SDL Linkage Review

### Current linkage
- `graphics_init()` -> `lcd_driver_init()`.
- `lcd_driver_init()`:
  - initializes SDL,
  - creates window,
  - obtains frame buffer pointer from SDL surface,
  - registers keyboard, mouse position, mouse delta, and mouse wheel handlers.
- `graphics_flip_frame()` -> `lcd_driver_update_window()` -> `sdl_event_loop()`.

### Findings
- ✅ LCD driver is operationally linked to SDL window/events.
- ✅ Event pump and render scheduling were separated:
  - `lcd_driver_update_window()` explicitly calls `sdl_pump_events()` then `sdl_window_process()`.
  - render scheduling is no longer hidden inside SDL event polling.
- ✅ Pixel buffer typing issue was fixed:
  - `lcd_driver.c` now stores framebuffer as `PIXEL_TYPE_T *`.
  - scroll/memory operations now use `sizeof(PIXEL_TYPE_T)`.
  - SDL pixel format is explicitly RGB565 (`PIXEL_TYPE_T` = `uint16_t`) across the SDL/LCD path.
  - legacy `TIMA_LINUX` pixel-format branch was removed.

### Verdict (LCD linkage)
**Linked, functionally complete, and cleaner**; pixel-type/macro mismatch concern is resolved.

---

## 4) Portability and Reuse Assessment

### Key portability blockers
1. **Build system coupling** (`cmake/CMakeLists.txt`):
   - hardcoded SDL build path in `link_directories(...)`.
   - `find_package(SDL2 REQUIRED)` commented out.
   - fixed platform macros and assumptions.
2. **API boundary not fully coherent**:
  - SDL window integration now exposes explicit mouse position/delta/wheel handler contracts.
  - `library_entry_point()` implementation is still pending.
3. **Project-specific dependencies in SDL layer**:
   - direct dependency on `types.h`, `heap_mngr.h` and project custom allocators.
4. **Lifecycle/resource robustness issues** in `sdl_window.c`:
   - potential use-after-free in `sdl_terminate()` iteration pattern.
   - error paths in `sdl_create_window()` can leak already-created SDL resources.
   - list tail (`last_instance`) handling is incomplete when deleting last node.

### Reuse verdict
The SDL module is currently **application-integrated**, not yet a clean reusable portable module.

---

## 5) Recommended Fix Plan (Priority)

### P0 (correctness)
1. Fix mouse event state in `sdl_mouse.c`:
   - persist button state across calls,
   - initialize deltas safely,
   - emit only relevant callback per event type,
   - add explicit wheel handling (`SDL_MOUSEWHEEL`).
2. ✅ Align platform macro contract (`TIMA_LINUX` vs `_USE_LINUX`) and pixel format behavior.
3. ✅ Make framebuffer type-safe across pixel formats (`PIXEL_TYPE_T` usage across LCD/graphics path).

### P1 (portability)
1. Replace hardcoded SDL paths with `find_package(SDL2 REQUIRED)` + imported targets.
2. Decouple SDL library from project memory manager (`malloc/free` abstraction or injectable allocator).
3. Complete or remove `sdl_api_t/library_entry_point` abstraction to avoid dead API surface.

### P2 (maintainability)
1. Separate event pump from render tick for clearer embedding in other app loops.
2. Add small tests/sanity checks for key translation and mouse packet encoding.

---

## 6) Direct Answers to Your Questions

- Are keyboard hooks implemented correctly?
  - **Yes, now robustly implemented** for current scope.

- Are mouse hooks (position and wheel) implemented correctly?
  - **Yes. Position, delta, and wheel are implemented and wired.**

- Is LCD driver well linked to SDL?
  - **Yes, functionally linked and now architecturally cleaner**, with explicit event-pump + render calls in LCD update path.

- Is SDL module portable for other projects right now?
  - **Not yet**. It needs P0/P1 fixes before reliable reuse.

---

## 7) Minimal Acceptance Criteria for “Portable SDL Module”

Consider module portable when all items below are true:
- Keyboard, mouse position, mouse delta, and mouse wheel all have explicit callback contracts and tests.
- No hardcoded local SDL library/include paths in CMake.
- Public API is complete and implemented (`sdl_api_t` contract matches actual features).
- Framebuffer type is format-safe across 16/32-bit pixel modes.
- SDL layer builds without project-private services (`heap_mngr`, app-specific macros) unless injected via interface.

---

## 8) Re-review Update (Mouse API Readiness)

Scope note: Apple IIe behavioral mapping is intentionally deferred; this update focuses on API availability for future implementation.

### Implemented now
- ✅ `SDL_MOUSEWHEEL` is handled in event loop and dispatched.
- ✅ Mouse event correctness in `sdl_mouse.c` is fixed (persistent button state, valid per-event payload emission).
- ✅ Mouse wheel callback contract is available through SDL window API and driver hook.
- ✅ Mouse packet tags no longer conflict with keyboard tags (`INPUT_TAG_MOUSE_*` use a separate range).
- ✅ Absolute mouse position API is now available:
  - SDL absolute callback is registered in LCD init path.
  - Driver-level absolute position storage/getters are available.
  - Driver-level position bounds setter/getter are available, with bounds initialized from LCD dimensions.
  - Input-layer wrappers expose position/bounds for future board/emulator consumers.

### Still pending
- ⚠ `library_entry_point()` implementation and full API packaging/consumption remain pending.
- ⚠ SDL CMake linkage cleanup remains pending.
- ⚠ Apple IIe board path does not yet consume absolute/wheel values (deferred by scope).

### Newly completed in this iteration
- ✅ `lcd_driver_update_window()` now orchestrates event pumping and window presentation explicitly.
- ✅ SDL event loop no longer mixes render tick scheduling with event polling.
