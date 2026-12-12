# Apple II / IIGS Co-Simulation Strategy

**Date**: 13 May 2026  
**Status**: Draft — design proposal (not a test plan; see [apple2_top_test_plan.md](apple2_top_test_plan.md) for verification).  
**Related**:
- [apple2_top_design.md](apple2_top_design.md)
- [onboard_io_design_2026-03-23.md](onboard_io_design_2026-03-23.md) (SPI register interface)
- [apple2-disk-ii-reference.md](../docs_architecture/apple2-disk-ii-reference.md)
- `co-simulation/` — C-language host components

---

## 1. Purpose

This document defines how the **Verilator-generated C++ library** built from the RTL under `rtl/` is integrated with the **C-language emulator components** under `co-simulation/` to produce a host-side, GUI-driven Apple II / IIGS emulator that exercises the RTL exactly as it would run on real hardware.

The result is **not** a replacement for the RTL test plan. It is a higher-level integration harness that:

- Drives the RTL at full system rate with realistic CPU traffic from `rtl_cpu_65816`.
- Streams real keyboard, paddle, and mouse input from SDL into the SPI-slave host port.
- Renders the RTL's VGA output into an SDL window for human inspection.
- Materialises `.dsk` / `.po` disk images through the filesystem driver and feeds them to the Disk II controller block via SPI `0x10` / `0x11`.

The harness is the long-term home for interactive software regressions (DOS 3.3 boot, ProDOS boot, Applesoft demos, IIGS GS/OS boot once the SHR + IWM path is fleshed out).

---

## 2. Component Inventory

| Layer            | Path                                             | Role in the co-sim                                       |
|------------------|--------------------------------------------------|----------------------------------------------------------|
| RTL              | `rtl/apple2_top.v` (+ sub-modules)              | Verilated into `obj_dir/Vapple2_top.{h,cpp}`             |
| CPU model        | `co-simulation/rtl_cpu_65816/`                  | Cycle-stepped 65C816 with a discrete bus phase           |
| Video host       | `co-simulation/sdl_library/sdl_window.*`        | Receives RGB pixels from the RTL VGA pads                |
| Input host       | `co-simulation/sdl_library/sdl_input.*` + `drivers/input_drv.*` | Keyboard, paddle, button, mouse capture        |
| Mouse host       | `co-simulation/sdl_library/sdl_mouse.*`         | Mouse delta → IIGS mouse register                        |
| Disk image I/O   | `co-simulation/drivers/filesys_drv.*`           | Reads `.dsk` / `.po` images from disk                    |
| Disassembler     | `co-simulation/disasm_65816/`                   | Trace + breakpoint support                               |

---

## 3. Top-Level Topology

```
                         +---------------------------+
        SDL keyboard ───►│   input_drv (drivers/)    │───► key codes, paddle, btn
        SDL mouse    ───►│                           │
                         +-------------┬-------------+
                                       │
                                       ▼
   .dsk / .po file ◄──►  filesys_drv   ▼
                                +------┴-----------------------+
                                │   cosim_main (new harness)   │
                                │                              │
                                │  ┌─────────────────────────┐ │
                                │  │ SPI master state machine│ │   ┌─────────────────┐
                                │  └───────────┬─────────────┘ │   │ Vapple2_top     │
                                │              │ spi_*         │   │ (Verilator)     │
                                │              ▼               │   │                 │
                                │  ┌──────────────────────────┐│   │ cpu_addr/data   │
   rtl_cpu_65816 ◄──────────────┼─►│ CPU bus shim             ││──►│ cpu_rw/phi      │
   (struct rtl_access_t)         │ │ (drive cpu_din from C,   ││   │ cpu_dout        │
                                │  │  sample cpu_dout to C)   ││◄──│ mem_*           │
                                │  └──────────────────────────┘│   │ vga_*           │
                                │              ▲               │   │ spi_*           │
                                │              │ memory model  │   └─────────────────┘
                                │  ┌───────────┴─────────────┐ │            │
                                │  │ SDRAM model (1 MiB std, │ │◄───────────┘ vga_r/g/b,
                                │  │  16 MiB IIGS)           │ │              hsync, vsync, de
                                │  └─────────────────────────┘ │
                                +──────────────────────────────+
                                       │ rgb scanline buffer
                                       ▼
                              sdl_window (SDL Texture)
```

The harness owns the simulation clock and decides when to call `Vapple2_top::eval()`.

---

## 4. Build Integration

### 4.1 Verilator build

`./rtl/build.sh` is the single entry point for all Verilator work. Invoking it on `apple2_top.v` elaborates the full design hierarchy, runs lint (`-Wall`), and emits the C++ library under `rtl/obj_dir/`:

```sh
cd rtl && ./build.sh apple2_top.v
```

The build script manages all include paths (`-y rtl/mmu`, `-y rtl/apple2_video`, `-y rtl/onboard_io`) so callers need not repeat them. The output artefacts are:

| File | Purpose |
|---|---|
| `obj_dir/Vapple2_top.h` | C++ model header |
| `obj_dir/Vapple2_top.cpp` | C++ model implementation |
| `obj_dir/Vapple2_top.mk` | Make fragment for downstream link |
| `obj_dir/libVapple2_top.a` | Static library (after `make -C obj_dir`) |

Both testbenches and the co-simulation harness link against `libVapple2_top.a` by including `Vapple2_top.mk` in their own Makefile:

```
co-sim_app / testbench
  ├── obj_dir/libVapple2_top.a       (RTL, built by build.sh)
  ├── co-simulation/rtl_cpu_65816/   (CPU)
  ├── co-simulation/drivers/         (input, filesys)
  ├── co-simulation/sdl_library/     (SDL window + input + mouse)
  └── -lSDL2 -lverilated -lpthread
```

No Verilator invocation should bypass `build.sh`; lint conformance is part of the build gate (see §6 of the static-checks note in [apple2_top_test_plan.md](apple2_top_test_plan.md)).

### 4.2 Suggested directory layout (additions)

> **Note**: the exact shape of `cosim_main` and the per-component harness files will be defined once all RTL development material is reviewed. The layout below is indicative and subject to revision.

```
co-simulation/
├── cosim_main.cpp            TBD — harness entry point (owns Vapple2_top instance)
├── cosim_clock.cpp/.h        TBD — clock divider (100.7 MHz sys / 1 MHz cpu / SPI)
├── cosim_bus.cpp/.h          TBD — adapter: rtl_access_t ↔ cpu_addr/cpu_din/cpu_dout
├── cosim_spi_master.cpp/.h   TBD — drives spi_sck/spi_mosi/spi_cs_n, models the host
├── cosim_sdram.cpp/.h        TBD — backing store for mem_rd/mem_wr (single-cycle)
├── cosim_video.cpp/.h        TBD — vga_r/g/b/hsync/vsync/de → SDL texture
└── Makefile                  TBD
```

`rtl_cpu_65816` is reused as-is; the harness drives `rtl_cpu_execute()` once per CPU phase and forwards bus transactions into the verilated model.

---

## 5. Clock & Time Domains

The RTL runs at a 100.7 MHz system clock and produces a 1.022 MHz CPU pulse (`cpu_phi_pulse`) internally. The harness mirrors this with three counters:

| Domain        | Source                          | Resolution in `eval()` calls                  |
|---------------|---------------------------------|-----------------------------------------------|
| sys_clk       | harness master tick             | 1 call per virtual ns (or coarser, see §5.1)  |
| cpu_clk       | sys_clk ÷ 98 (≈ 1.022 MHz)      | toggled in C; fed to `cpu_clk` input          |
| spi_sck       | sys_clk ÷ N (e.g. 25)           | toggled in C by `cosim_spi_master`            |
| vga_pixel_clk | derived inside the RTL          | observed via `vga_de`                         |

### 5.1 Practical stepping rate

For interactive use we run sys_clk in **batched** evaluations: every host frame (60 Hz), the harness advances the simulated time by `100.7 MHz / 60 ≈ 1.68 M sys cycles`. This keeps the SDL event loop responsive and bounds latency to one frame.

Real-time tracking is optional and gated by `cpu_real_time` in `rtl_access_t`.

---

## 6. CPU Bus Bridging (`cosim_bus`)

The 65C816 model expresses each bus transaction as a state-machine inside `rtl_access_t` (`Instr_State_BusRead`, `Instr_State_BusWrite`). The bridge:

1. Detects a transition into a bus state and drives:
   - `cpu_addr ← state->addr_req[23:0]`
   - `cpu_rw   ← (state->instr_state == BusRead) ? 1 : 0`
   - `cpu_din  ← state->data_xfer[7:0]`  (on writes)
   - `cpu_clk  ← 1` for one sys-clock window
2. Calls `top->eval()` until `mem_ready` is high.
3. On reads, samples `cpu_dout` and writes it back to `state->data_temp`.
4. Releases the bus (`cpu_clk ← 0`).
5. Calls `rtl_cpu_complete()`.

`apple2_memory` already provides the `mem_ready` handshake to back-pressure the CPU when an SDRAM cycle stalls.

---

## 7. SDRAM Backing Store (`cosim_sdram`)

A flat `uint8_t backing[16 << 20]` array satisfies `mem_addr`/`mem_rd`/`mem_wr`/`mem_wdata`/`mem_rdata`/`mem_done`. Latency model: fixed 7-cycle `WAIT`, then a single-cycle `mem_done` pulse aligned with data (reads) or with the byte-mask update (writes). This matches the contract `apple2_memory` expects from the FPGA SDRAM controller in synthesis, where `mem_done` acknowledges completion of both reads and writes so `mem_ready` can stall the CPU across the full write latency.

The boot ROM and (eventually) the slot-6 PROM are pre-loaded into known regions at startup.

---

## 8. SPI Master (`cosim_spi_master`)

The harness implements the **SPI master** described in [onboard_io_design_2026-03-23.md §4](onboard_io_design_2026-03-23.md). It exposes a tiny request queue:

```c
typedef enum { SPI_READ, SPI_WRITE } spi_op_t;
typedef struct {
    spi_op_t op;
    uint8_t  addr;     // A[4:0]
    uint16_t data;     // D[10:0]
    uint16_t response; // populated for READs on completion
    void    (*done)(struct spi_req_t*);
} spi_req_t;
```

Each enqueued frame is shifted out 16 bits MSB-first by toggling `spi_cs_n`, `spi_sck`, and `spi_mosi`, observing `spi_miso`. The master is round-robin across four "agents":

| Agent              | Frames sent                                                                                  |
|--------------------|----------------------------------------------------------------------------------------------|
| Keyboard agent     | `0x00 W` (push key), `0x01 R` (poll strobe)                                                  |
| Paddle agent       | `0x02..0x05 W` (load values from `input_drv`)                                                |
| Button agent       | `0x06 W` (override mask from `input_drv`)                                                    |
| Comm channels      | `0x07/09/0B/0D R`, `0x08/0A/0C/0E W` for each active channel                                 |
| **Disk II agent**  | `0x10 R` (poll status), `0x11 R` / `0x11 W` (nibble shuttle, see §9)                          |

The default frame returns aggregated status (`{5'b0, kbd_strobe, 2'b0, comm_agg_status}`), so a single idle frame already reveals whether any agent has work to do.

---

## 9. Disk II Streaming (`cosim_spi_master::disk_agent`)

The disk agent is the most complex of the master agents because it is responsible for **all** GCR encoding and timing.

### 9.1 Image lifecycle

1. At startup, the harness calls `filesys_drv_image_access("DISK1.DSK", Disc_Mode_Read, 0, buf, 0x23000)`.
2. The agent converts each 256-byte sector to its 343-byte 6-and-2 nibble form (see `apple2-disk-ii-reference.md §3`).
3. The result is held as `nibble_track_t track_cache[35]`, each ~6 656 bytes long, plus self-sync padding.
4. On image close, dirty tracks are decoded back to sectors and written through `filesys_drv_image_access(..., Disc_Mode_Write, ...)`.

### 9.2 Per-frame loop

Inside the harness frame (≈ 16.7 ms wall time, 17 k CPU cycles):

```
poll_status:
    enqueue SPI 0x10 R                                       ← gets disk_status[10:0]
    on response:
        if (status.motor_on == 0)        skip until next frame
        if (status.cpu_rx_consumed == 1) enqueue 0x11 W with next nibble at
                                          track_cache[status.curr_track][head_pos]
                                         and advance head_pos
        if (status.cpu_tx_pending == 1)  enqueue 0x11 R; on response, splice
                                          response[7:0] into the dirty track
```

The agent must produce one nibble every ≥ 32 µs of simulated CPU time (`apple2-disk-ii-reference.md §5`). With the harness running at near-real-time, that is ~30 nibbles per host frame at the polled rate of 60 Hz — a 32-deep ring buffer in the agent absorbs the jitter.

### 9.3 Boot PROM

The slot-6 PROM at `$C600`–`$C6FF` is provided by `apple2_memory` via the slot-ROM region. The harness uses the same SDRAM backing-store that `apple2_memory` reads from, so the PROM is available to the CPU automatically once the backing store is pre-loaded at startup — no special harness helper is required.

---

## 10. Input Path (`drivers/input_drv` → SPI master)

The existing `input_drv_keyboard_has_data()` / `input_drv_keyboard_read()` API maps onto the keyboard agent. The harness:

1. Each frame, drains `input_drv` until `keyboard_has_data()` returns false.
2. Enqueues `SPI 0x00 W` per key, but **only after** confirming `kbd_strobe == 0` via `SPI 0x01 R` (this matches the design's recommended SPI master protocol).
3. Updates paddle counters from `input_drv_get_paddle_values()` once per frame (paddle reload is idempotent).
4. Drives `btn_override` from `input_drv_get_open_apple()` / `input_drv_get_close_apple()`.

Mouse deltas (when running the IIGS profile) are pushed through the mouse register on a future SPI address; left as an open item.

---

## 11. Video Path (`cosim_video`)

Each sys-cycle the harness samples `top->vga_de`, `top->vga_hsync`, `top->vga_vsync` and writes pixels into a frame buffer:

```c
if (vga_de) {
    fb[y * VGA_W + x] = (vga_r << 20) | (vga_g << 12) | (vga_b << 4);
    x++;
}
if (vga_hsync_falling) x = 0, y++;
if (vga_vsync_falling) y = 0, sdl_window_present(fb);
```

`sdl_window_present()` is added to the existing `sdl_window` API and uploads the frame buffer to an `SDL_Texture` using `SDL_UpdateTexture`. Latency target: one VGA frame (≈ 17 ms) end-to-end.

---

## 12. Trace, Determinism, and Headless Mode

### 12.1 Determinism

The harness has two run modes:

- **Real-time**: SDL drives wall-clock; CPU runs as close to 1 MHz as the host allows; recommended for interactive use.
- **Deterministic**: SDL events are scripted from a `.script` file; sys-cycle count is fixed per "tick"; recommended for regression runs.

The deterministic mode shares the test-plan testbench style — the same `.script` files can drive both the pure-RTL Verilator testbench and the co-sim app.

### 12.2 Trace

- `disasm_65816` provides per-instruction trace via `instr_trace[]`.
- Optional VCD: `top->trace(...)` is wired behind a `-DVM_TRACE` flag in the Makefile; off by default.
- The harness can dump every SPI frame (`addr`, `data`, `response`, `timestamp`) to a CSV for post-hoc analysis.

### 12.3 Headless mode

Setting `SDL_VIDEODRIVER=dummy` plus a CLI flag skips window creation and runs the deterministic loop, producing a final frame buffer hash + the SPI/CPU trace. This is what CI uses for boot regressions.

---

## 13. Phasing Plan

| Phase | Deliverable                                                                | Depends on |
|-------|----------------------------------------------------------------------------|------------|
| 1     | `cosim_main` + `cosim_clock` + `cosim_bus` + `cosim_sdram` boot to `$E000`| All RTL development reviewed; `cosim_main` design TBD |
| 2     | `cosim_video` rendering the TEXT-40 screen                                 | 1          |
| 3     | `cosim_spi_master` with keyboard + paddle agents (interactive Applesoft)  | 2          |
| 4     | Disk II agent streaming a `.dsk` (DOS 3.3 boot)                            | 3, slot-6 PROM via `apple2_memory` |
| 5     | Deterministic/headless mode + CI integration                               | 4          |
| 6     | IIGS SHR + mouse + GS/OS boot                                              | 5, MMU IIGS regressions |

Phases 1–3 produce a usable interactive emulator before Disk II is required, so the harness has value early.

---

## 14. Out of Scope

- Hard-drive (Smartport / IDE) controller — not modelled in RTL yet.
- Real-time clock — emulated entirely host-side; not co-simulated.
- Cycle-accurate audio mixing — `speaker_out` toggles are timestamped; sample rendering is a SDL post-process step.
- Replacement of the test plan in [apple2_top_test_plan.md](apple2_top_test_plan.md). The co-sim harness **augments** the test plan with end-to-end interactive regressions; it does not subsume the per-block unit tests.
