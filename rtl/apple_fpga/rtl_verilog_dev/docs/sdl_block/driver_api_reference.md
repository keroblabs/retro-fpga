# Host/Target Development Reference Manual

Date: 2026-03-15
Audience: emulator developers, embedded developers, and platform integrators.

---

## 0) Purpose

This document defines the development workflow for building features on a hosted (SDL) environment first, then porting the same application/emulator code to embedded target hardware with minimal rework.

Primary goal:

- keep application logic portable and independent from host integration details.

---

## 1) Terminology

### Application-Facing Driver API

The portable API used by emulator/application code.

- Header: `drivers/drivers.h`
- Must be valid for both host and target builds.

### Host Integration API

Host-only integration surface (SDL callback wiring, host screen macros, host bootstrap).

- Header: `drivers/drivers_sdl.h`
- Used only by host wrapper/integration code.

### Host Wrapper

A platform module that adapts host runtime (SDL) events and lifecycle into the portable driver API expectations.

### Target BSP Layer

Board Support Package integration on embedded hardware that feeds hardware events/state into the same application-facing driver semantics.

### Portability Boundary

The strict interface line between portable core code and platform-specific integration.

---

## 2) Architectural Rule Set

1. Core application/emulator code includes only `drivers.h`.
2. Core code never includes or calls `drivers_sdl.h` APIs.
3. Host wrapper code may include `drivers_sdl.h`.
4. Target BSP code must implement equivalent runtime behavior without SDL dependency.
5. Any API needed by core code must first exist in `drivers.h`.

---

## 3) Canonical Application-Facing API (`drivers.h`)

### Keyboard Driver

- `void keypad_driver_init(void);`
- `void keypad_driver_process(void);`
- `bool_t keypad_driver_has_data(void);`
- `uint8_t keypad_driver_read_data(void);`

### Mouse Driver

- `void mouse_driver_init(void);`
- `void mouse_driver_process(void);`
- `bool_t mouse_driver_has_movement_event(void);`
- `bool_t mouse_driver_has_wheel_event(void);`
- `void mouse_driver_set_scale_mul(int32_t scale_mul);`
- `void mouse_driver_get_delta(int16_t *delta_x, int16_t *delta_y, uint8_t *button_mask);`
- `void mouse_driver_get_wheel(int32_t *wheel_x, int32_t *wheel_y);`
- `void mouse_driver_set_position_bounds(uint16_t max_posx, uint16_t max_posy);`
- `void mouse_driver_get_position_bounds(uint16_t *max_posx, uint16_t *max_posy);`
- `bool_t mouse_driver_get_position(uint16_t *posx, uint16_t *posy, uint8_t *button_mask);`

### LCD Driver

- `uint32_t lcd_driver_init(const char *name);`
- `uint16_t lcd_driver_get_width(void);`
- `uint16_t lcd_driver_get_height(void);`
- `void lcd_driver_clear_screen(void);`
- `void lcd_driver_update_window(void);`
- `void lcd_driver_do_scroll(uint16_t height);`
- `void lcd_driver_set_pixel(uint16_t in_posx, uint16_t in_posy, uint16_t colour);`
- `void lcd_driver_show_bitmap_rgb(uint16_t posx, uint16_t posy, uint16_t width, uint16_t height, uint16_t *bitmap, int use_transparent);`
- `void lcd_driver_fill_colour(uint16_t in_posx, uint16_t in_posy, uint16_t in_width, uint16_t in_height, uint16_t colour);`

---

## 4) Shared Input Constants (`drivers.h`)

Keyboard tags:

- `INPUT_TAG_KEY_SPECIAL_KEYS`
- `INPUT_TAG_KEYDOWN`
- `INPUT_TAG_KEYUP`

Mouse tags:

- `INPUT_TAG_MOUSE_POS_X`
- `INPUT_TAG_MOUSE_POS_Y`
- `INPUT_TAG_MOUSE_DELTA_X`
- `INPUT_TAG_MOUSE_DELTA_Y`
- `INPUT_TAG_MOUSE_BUTTON`
- `INPUT_TAG_MOUSE_WHEEL_X`
- `INPUT_TAG_MOUSE_WHEEL_Y`

Rule: use symbolic constants only; never hardcode tag values.

---

## 5) Mouse Event/Polling Contract

The mouse driver exposes two event flags:

- movement event flag (delta + absolute position updates)
- wheel event flag

Flag clearing semantics:

- movement flag clears when reading via:
  - `mouse_driver_get_delta(...)` or
  - `mouse_driver_get_position(...)`
- wheel flag clears when reading via:
  - `mouse_driver_get_wheel(...)`

This is the required polling contract for both host and target builds.

---

## 6) Host-First Development Workflow

### Phase A — Feature Design (Portable First)

1. Define required behavior in platform-neutral terms.
2. Verify required APIs exist in `drivers.h`.
3. If missing, add API to `drivers.h` first (before any SDL-specific implementation).

### Phase B — Hosted Bring-Up (SDL Wrapper)

1. Implement host integration in wrapper modules using `drivers_sdl.h`.
2. Validate behavior in desktop loop (input/render/timing).
3. Keep all feature logic in portable modules only.

### Phase C — Portability Gate

Before target porting, confirm:

- no core source includes `drivers_sdl.h`
- no core symbol references host callback APIs
- behavior is testable through `drivers.h` API only

### Phase D — Target Porting

1. Implement target BSP event/feed path to match `drivers.h` semantics.
2. Map target input/display timing into same polling contract.
3. Run same functional tests/scenarios used in host bring-up.

### Phase E — Convergence

1. Fix behavior differences in platform layer, not core feature layer.
2. Keep `drivers.h` stable unless truly needed by both platforms.
3. Update docs/checklists after parity is reached.

---

## 7) Responsibilities by Layer

### Portable Core (Emulator/Application)

- Owns feature behavior and state machines.
- Uses only `drivers.h`.
- Must compile for both host and target without code branching on platform APIs.

### Host Wrapper (SDL)

- Owns event callback wiring and window/bootstrap details.
- Uses `drivers_sdl.h`.
- Must not contain emulator core rules.

### Target BSP

- Owns hardware ISR/input/display integration.
- Must provide behavior equivalent to host wrapper from core perspective.

---

## 8) Porting Readiness Checklist

Use this checklist before moving hosted code to target:

- [ ] Feature logic has no SDL includes.
- [ ] Core includes only `drivers.h`.
- [ ] No calls to host integration APIs from core modules.
- [ ] Input behavior validated through keyboard/mouse polling APIs.
- [ ] Display behavior validated through LCD driver APIs.
- [ ] Mouse event flag semantics validated.
- [ ] Timing assumptions documented (loop frequency, debounce, accumulation).
- [ ] Error handling and default states defined for missing events.

---

## 9) Common Anti-Patterns

1. Adding a feature only in host wrapper without portable API contract.
2. Exposing SDL-specific types in portable headers.
3. Reading host callback data directly from core modules.
4. Fixing target issues by changing core logic for a host quirk.
5. Letting `drivers_sdl.h` leak into emulator or VT100 modules.

---

## 10) Recommended Project Skeleton

Portable:

- `source/` (application/emulator)
- `drivers/` portable interfaces and logic (`drivers.h`)

Host integration:

- `drivers/drivers_sdl.h`
- host wrapper modules (SDL bootstrap + callback wiring)

Target integration:

- BSP modules feeding keyboard/mouse/lcd behavior into portable driver contract

---

## 11) Related Documents

- `docs/sdl_wrapper_reference.md` (host wrapper usage)
- `docs/sdl_block_reference.md` (SDL block implementation reference)
- `docs/vt100-module-specification.md` (VT100 module behavior)

---

## 12) Release Gates and Target Deployment Procedure

This section defines the mandatory gates and pass procedures before code is deployed to target hardware.

### Gate 1 — API Boundary Compliance

Pass criteria:

- Core modules include only `drivers.h`.
- No core references to `drivers_sdl.h` symbols.
- New features requiring platform behavior are represented in portable APIs first.

Required evidence:

- Code search output showing no host API leakage in core paths.
- Review note confirming boundary compliance.

### Gate 2 — Hosted Functional Completion

Pass criteria:

- Feature behavior works in hosted environment.
- Input/output paths use portable APIs only.
- No regressions in existing host behavior.

Required evidence:

- Host run log with tested scenarios.
- Short scenario matrix (what was tested and expected output).

### Gate 3 — Portability Readiness

Pass criteria:

- Porting assumptions documented (timing, event rates, display constraints, memory assumptions).
- Target integration points identified (BSP hooks, ISR feed points, display update cadence).

Required evidence:

- Porting notes attached to change.
- Mapping table from host behavior to target implementation points.

### Gate 4 — Target Bring-Up Verification

Pass criteria:

- Target boots and initializes driver stack.
- Keyboard input, mouse/event semantics (if applicable), and display updates are functional.
- No blocking faults (hangs, watchdog resets, fatal asserts) in smoke tests.

Required evidence:

- Target boot/run logs.
- Smoke test report with pass/fail status.

### Gate 5 — Behavior Parity (Host vs Target)

Pass criteria:

- Equivalent scenarios produce equivalent observable behavior.
- Differences are documented and accepted (when hardware-specific).

Required evidence:

- Host vs target comparison table.
- List of accepted deltas with rationale.

### Gate 6 — Stability and Soak

Pass criteria:

- Extended run completes without critical faults.
- Event polling and rendering remain stable over time.

Required evidence:

- Soak duration, runtime conditions, and resulting logs.

### Gate 7 — Release Sign-Off

Pass criteria:

- All prior gates marked PASS.
- Open defects triaged; none are release-blocking.
- Owner approvals captured.

Required evidence:

- Signed release checklist.
- Final build identifier and deployment package reference.

---

## 13) Passing Procedure (Step-by-Step)

1. Run boundary compliance checks (Gate 1).
2. Complete hosted validation and record scenario results (Gate 2).
3. Complete portability documentation and target mapping (Gate 3).
4. Execute target smoke tests and collect logs (Gate 4).
5. Run parity scenarios and document any accepted deltas (Gate 5).
6. Execute soak run under expected operating conditions (Gate 6).
7. Complete sign-off checklist and publish release artifacts (Gate 7).

### Mandatory Release Artifacts

- Build ID / commit reference.
- Host validation report.
- Target smoke + soak reports.
- Host/target parity matrix.
- Open issues list with severity and disposition.
- Deployment notes (including rollback guidance).

### Deployment Readiness Rule

Code is ready for target deployment only when all gates are PASS and mandatory artifacts are attached to the release record.

---

## 14) Release Checklist Template (Ready to Fill)

Copy/paste this block into PRs, release tickets, or deployment records.

```markdown
# Release Checklist — Host to Target Deployment

## Metadata
- Feature/Release Name:
- Build ID:
- Commit/Tag:
- Date:
- Owner:
- Target Platform:

## Gate Status
- [ ] Gate 1 — API Boundary Compliance: PASS
- [ ] Gate 2 — Hosted Functional Completion: PASS
- [ ] Gate 3 — Portability Readiness: PASS
- [ ] Gate 4 — Target Bring-Up Verification: PASS
- [ ] Gate 5 — Behavior Parity (Host vs Target): PASS
- [ ] Gate 6 — Stability and Soak: PASS
- [ ] Gate 7 — Release Sign-Off: PASS

## Gate 1 Evidence (API Boundary)
- Core-only includes verified (`drivers.h` only):
- No `drivers_sdl.h` leakage in core modules:
- Reviewer confirmation:

## Gate 2 Evidence (Hosted Functional)
- Host test scenarios executed:
- Expected vs observed summary:
- Regression check result:

## Gate 3 Evidence (Portability)
- Timing assumptions documented:
- Input/output mapping documented:
- BSP integration points listed:

## Gate 4 Evidence (Target Bring-Up)
- Target boot log attached:
- Smoke tests executed:
- Blocking faults observed (if any):

## Gate 5 Evidence (Parity)
- Host/target comparison matrix attached:
- Accepted deltas listed (with rationale):

## Gate 6 Evidence (Soak)
- Soak duration:
- Runtime conditions:
- Result summary:

## Mandatory Artifacts
- [ ] Build ID / commit reference
- [ ] Host validation report
- [ ] Target smoke report
- [ ] Target soak report
- [ ] Host/target parity matrix
- [ ] Open issues list (severity + disposition)
- [ ] Deployment + rollback notes

## Open Issues
- Issue ID:
- Severity:
- Blocking? (Y/N):
- Disposition:

## Sign-Off
- Engineering Owner:
- QA/Validation Owner:
- Platform/BSP Owner:
- Release Approval:

## Final Decision
- [ ] APPROVED FOR TARGET DEPLOYMENT
- [ ] NOT APPROVED

Notes:
```
