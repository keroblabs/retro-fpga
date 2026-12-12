# SDL Wrapper Reference

Date: 2026-03-15
Audience: GUI application developers using host emulation via SDL.

---

## Purpose

This document describes how to use the SDL host wrapper layer to run applications with desktop GUI input/output while keeping the emulator/application logic independent from SDL internals.

The SDL wrapper is an integration layer around the application-facing driver API:

- Application-facing API: `drivers/drivers.h`
- SDL host integration API: `drivers/drivers_sdl.h`

---

## Layering Contract

1. Application and emulator code depend only on `drivers.h`.
2. Host-specific bootstrap and callback wiring depend on `drivers_sdl.h`.
3. SDL event callbacks are never consumed directly by emulator/application logic.

---

## Host Integration Entry Points

Declared in `drivers_sdl.h`:

- `drivers_init(const char *window_name)`
- `keypad_driver_event_key(...)`
- `mouse_driver_event_mouse(...)`
- `mouse_driver_event_wheel(...)`
- `mouse_driver_event_position(...)`

Screen/layout macros for host path are also defined there:

- `SDL_SCREEN_WIDTH`, `SDL_SCREEN_HEIGHT`
- `PIXEL_X_SCALE`, `PIXEL_Y_SCALE`
- `LCD_SCREEN_WIDTH`, `LCD_SCREEN_HEIGHT`

---

## Minimal Host Startup Pattern

1. Call `drivers_init("App Name")` from host startup.
2. Run the normal application loop (`graphics_process`, core execution, input processing).
3. Keep input consumption through `input_drv`/application APIs only.

This preserves portability because only startup wiring is host-specific.

---

## Recommended Wrapper Design for GUI Apps

If building GUI applications with SDL support, place all SDL-only code in a wrapper module:

- `host/sdl_wrapper_init.c` (initialization and teardown)
- `host/sdl_wrapper_loop.c` (host loop orchestration)
- `host/sdl_wrapper_config.h` (window/configuration)

The wrapper should expose a platform-neutral interface, for example:

- `platform_drivers_init()`
- `platform_drivers_process()`
- `platform_drivers_shutdown()`

This keeps application code portable to embedded targets.

---

## Validation Checklist

- Application sources include `drivers.h`, not `drivers_sdl.h`.
- SDL callback symbols are referenced only by wrapper/host integration code.
- Input data consumed only through application-facing APIs.
- Build succeeds for host target without leaking SDL-only headers into core modules.

---

## Related Documents

- `docs/sdl_block_readme.md`
- `docs/sdl_block_reference.md`
- `docs/driver_api_reference.md`
- `docs/vt100-module-specification.md`
