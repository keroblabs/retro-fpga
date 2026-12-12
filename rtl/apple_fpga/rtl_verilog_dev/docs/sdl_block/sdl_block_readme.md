# SDL Block README

Date: 2026-03-14
Scope: reusable SDL input/window/framebuffer block for emulator frontends.

Related documents:
- `docs/sdl_block_reference.md`
- `docs/sdl_module_code_review_2026-03-14.md`
- `docs/sdl_session_log_2026-03-14.md`

---

## 1) Purpose

This SDL block provides a reusable runtime layer for emulator UIs with:
- keyboard event ingestion,
- mouse position/delta/wheel ingestion,
- RGB565 framebuffer presentation,
- SDL window lifecycle and event pumping.

The goal is to make platform/front-end integration predictable while keeping emulator core logic independent from SDL details.

---

## 2) Current Capabilities

### Keyboard
- Handles `SDL_TEXTINPUT`, `SDL_KEYDOWN`, and `SDL_KEYUP`.
- Sends normalized keyboard events through registered key callbacks.
- Uses explicit text input lifecycle (`SDL_StartTextInput`/`SDL_StopTextInput`).

### Mouse
- Handles absolute position (`SDL_MOUSEMOTION` + button coordinates).
- Handles relative delta (`xrel`, `yrel`).
- Handles wheel (`SDL_MOUSEWHEEL`).
- Tracks button state persistently across events.

### Framebuffer + Window
- SDL pixel format is fixed to RGB565.
- `PIXEL_TYPE_T` is `uint16_t`.
- Framebuffer access is type-safe (`PIXEL_TYPE_T*`).
- Event pumping and presentation are separated:
  - `sdl_pump_events()` for events,
  - `sdl_window_process()` for present tick.

---

## 3) Architecture

### Layers

1. SDL runtime (`sdl_library/`)
   - SDL init/quit and event dispatch
   - callback registration and routing per window
   - surface/texture/window management

2. Driver adaptation (`drivers/`)
   - translates SDL callbacks into internal protocol packets
   - exposes convenience APIs (mouse position/bounds)
   - connects LCD and input subsystem

3. Input decode (`source/input_drv.*`)
   - decodes protocol packets into consumable input state
   - exposes getters used by emulator-side logic

### Main update loop contract

Recommended call path:
- `graphics_process()`
  - `graphics_flip_frame()`
    - `lcd_driver_update_window()`
      - `sdl_pump_events()`
      - `sdl_window_process()`

This keeps `main` backend-agnostic and preserves SDL orchestration inside the display/input boundary.

---

## 4) Public/Practical API Surfaces

### SDL event/runtime entry points
- `sdl_init()`
- `sdl_is_running()`
- `sdl_pump_events()`
- `sdl_window_process()`
- `sdl_terminate()`

### Window callback registration
- `sdl_window_set_key_event(...)`
- `sdl_window_set_mouse_event(...)`            // absolute position
- `sdl_window_set_mouse_delta_event(...)`      // relative delta
- `sdl_window_set_mouse_wheel_event(...)`

### Input protocol tags (shared constants)
Defined in `drivers/drivers.h`:
- Keyboard: `INPUT_TAG_KEY_SPECIAL_KEYS`, `INPUT_TAG_KEYDOWN`, `INPUT_TAG_KEYUP`
- Mouse: `INPUT_TAG_MOUSE_DELTA_X`, `INPUT_TAG_MOUSE_DELTA_Y`, `INPUT_TAG_MOUSE_BUTTON`, `INPUT_TAG_MOUSE_WHEEL_X`, `INPUT_TAG_MOUSE_WHEEL_Y`

### Driver-level mouse APIs
- `mouse_driver_event_position(...)`
- `mouse_driver_event_mouse(...)`
- `mouse_driver_event_wheel(...)`
- `mouse_driver_set_position_bounds(...)`
- `mouse_driver_get_position_bounds(...)`
- `mouse_driver_get_position(...)`

### Input-level mouse APIs
- `input_drv_get_mouse_delta(...)`
- `input_drv_get_mouse_wheel(...)`
- `input_drv_get_mouse_position(...)`
- `input_drv_get_mouse_position_bounds(...)`

---

## 5) Integration Guide for Other Emulator Platforms

### Step 1: Initialize SDL/LCD and input pipeline
1. `graphics_init()`
2. `graphics_init_auto_vsync()` (optional, if using timer-driven present)
3. `input_drv_init()`

### Step 2: Register emulator-side consumers
- Keyboard consumer through existing keypad/input path.
- Mouse consumers via input driver getters (delta/wheel/position) as needed.

### Step 3: Run main loop
Per loop iteration (recommended ordering):
1. `graphics_process()`
2. emulator CPU/board execution
3. `input_drv_process()`
4. optional extra controllers/processors

### Step 4: Shutdown
- destroy LCD/window and deinit resources cleanly.

---

## 6) Reuse Assumptions (Important)

1. **Pixel format contract**
   - RGB565 only (`SDL_PIXELFORMAT_RGB565`, `PIXEL_TYPE_T = uint16_t`).
   - If another target format is required, reintroduce explicit conversion by config, not legacy macro drift.

2. **Threading model**
   - Rendering/present occurs through the graphics/LCD path.
   - If video DMA/render threads are used, keep locking consistent at graphics layer.

3. **SDL lifecycle ownership**
   - SDL init/quit managed by SDL block (`sdl_init`, quit handling in event pump).

4. **Protocol compatibility**
   - Any external consumer should use shared tags from `drivers/drivers.h`, never hardcoded values.

---

## 7) Portability Gaps Still Open

1. `library_entry_point()` is declared but not yet implemented as a packaged module export.
2. CMake still needs full SDL modern linkage (`find_package(SDL2 REQUIRED)` + imported targets) for clean reuse.
3. SDL layer still depends on project-local facilities (`types.h`, `heap_mngr`) and should be decoupled for standalone extraction.
4. `sdl_window.c` lifecycle robustness follow-up remains recommended (terminate iteration/error path tail handling).

---

## 8) Recommended Next Steps

### Priority A (module packaging)
1. Implement `library_entry_point()` returning a fully wired `sdl_api_t` function table.
2. Add a small smoke test that creates a window, registers handlers, pumps events, and presents.

### Priority B (build portability)
1. Replace hardcoded SDL paths with `find_package(SDL2 REQUIRED)`.
2. Validate build on a clean machine/container.

### Priority C (decoupling)
1. Introduce allocator abstraction so SDL block can avoid hard dependency on `heap_mngr`.
2. Minimize dependency on project-private headers in exported interfaces.

### Priority D (consumer onboarding)
1. For each target emulator platform, define mapping policy for:
   - keyboard control keys,
   - mouse delta/position,
   - wheel semantics (if applicable).
2. Keep platform mapping outside SDL runtime block to preserve reuse.

---

## 9) Quick Adoption Checklist

- [ ] Build links SDL via `find_package` targets.
- [ ] `library_entry_point()` implemented and validated.
- [ ] No magic input tags outside shared constants.
- [ ] `graphics_process()` drives `lcd_driver_update_window()` in host loop.
- [ ] Mouse position bounds initialized from target display dimensions.
- [ ] Keyboard/mouse smoke tests pass.
- [ ] Document platform-specific input mappings.
