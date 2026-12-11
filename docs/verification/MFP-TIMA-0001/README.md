# MFP-TIMA-0001 — Singleton heap verification

Executor: GitHub Copilot (assignee), 2026-12-11. This is implementation
evidence for independent review, not acceptance or integration approval.

## Revisions and preflight

| Item | Verified value |
| --- | --- |
| Source | `keroblabs/retro-fpga`, origin `git@github.com:keroblabs/retro-fpga.git` |
| Source branch | `multi-fpga-tima-0001`; integration branch `multi-fpga-reorg` untouched |
| Exact source baseline | [`3728495afdea882f04f7b59d86715d3a9a288504`](https://github.com/keroblabs/retro-fpga/commit/3728495afdea882f04f7b59d86715d3a9a288504); both remote tips matched it, the source checkout was clean, and `timaos_v45/` was present |
| Ticket | `keroblabs/ai-workforce:factory-m1-apple-cpld`, [MFP-TIMA-0001 at `41cf6ae24e0b6a9ae744d06bfdb0893007a0d5f6`](https://github.com/keroblabs/ai-workforce/blob/41cf6ae24e0b6a9ae744d06bfdb0893007a0d5f6/engineering-tickets/projects/multi-fpga/db/MFP-TIMA-0001.md) |
| Assignment | Ticket branch fast-forwarded to that revision before work; existing untracked workspace and prompt files preserved. Assignment recorded in `dad6646ed99a74cd56adbbe72962bb6783d8b001`. |
| Implementation | [`25bfa2a93e3837c9346f4cf32f135086cba9c168`](https://github.com/keroblabs/retro-fpga/commit/25bfa2a93e3837c9346f4cf32f135086cba9c168), parented directly on the source baseline |

## Implementation and decisions

- [The interface service](../../../timaos_v45/interface/heap.c) alone owns
  and initializes the singleton. It keeps first fit, block checks, splitting,
  coalescing, zeroing, accounting, and the existing locking. There is no
  fallback backing or public state, init, inspection or traversal API.
  Existing `sys_malloc`, `sys_free`, `sys_heap_total` and `sys_heap_used`
  delegate to the service. Framework production modules are unchanged.
- [Kernel startup](../../../timaos_v45/system/system.c) runs `POWERUP`,
  `CRITICAL`, then the existing heap size query before entering fiber or
  later init phases. The owner approved this gate (ticket N0008): unusable
  storage still returns from startup, but allocation-independent critical
  callbacks may already have run. There is no new kernel lifecycle API.
- GCC constructors only register entries; the linker registry retains the
  entries in `.list_section`. Both defer `heap_init` to `CRITICAL`. Callback
  order within that phase is not a dependency: `timer_init` opens static
  handles through `device_open_ex`; the registered clock drivers on Linux,
  H750 and F446 do not allocate and no board RTC driver is registered. F446
  `_cpu_critical_init` calls only its GPIO init hook. The production boot
  contract remains one call from main context.
- H750 had a second live `heap_t` for stacks. The owner approved reclaiming
  its existing 16,896 default bytes in the singleton's backing (ticket N0006).
  Default H750 fiber backing is now 49,664 bytes, with the same total reserved
  backing RAM. Owned stacks and applications can exhaust or fragment the
  shared heap; Linux stack mappings and caller-owned stacks are unchanged.
  H750 release checks for an accounting decrease under the saved IRQ mask
  rather than replacing the application's heap error handler. Linux and
  F446 heap providers are still 32 KiB.

### Changed paths

All implementation paths below are relative to `timaos_v45/`; the
verification commit adds this report only.

| Area | Paths |
| --- | --- |
| Heap move/API | `system/heap.c` → `interface/heap.c`; `system/heap.h` removed and replaced by `interface/heap.h` |
| Kernel | `system/system.c`, `system/system.h` |
| Console and boards | `applications/console_test/cmake/CMakeLists.txt`, `boards/host_linux/library/system_heap.c`, `boards/stm32h7/library/system_heap.c`, `boards/stm32h7/fiber/fiber_port.c` |
| Tests | `interface/tests/heap_startup_test.c` (new), `interface/tests/interface_test.c`, `system/tests/system_test.c`, `framework/tests/framework_test.c` |
| Guides | `README.md`, `system/README.md`, `interface/README.md`, `framework/README.md`, `boards/stm32h7/fiber/README.md`, `fiber/docs/fiber-architecture.md`, `fiber/docs/fiber-private-bss.md`, `fiber/docs/fiber-user-reference-guide.md` |

## Requirements

| Requirement | Evidence |
| --- | --- |
| R01 — ownership | Only `interface/heap.c` defines `heap_t` and one `static heap_t heap`. Old files and H750 allocator instance absent. Linux/H750/F446 symbols confirm a single state and backing per link. |
| R02 — singleton API | Public allocation, free, error-handler and query signatures have no instance argument. No public init/heap type. |
| R03 — startup | `DECLARE_INIT_CRITICAL_SECTION(heap_init)`. Both registries, both critical link orders, pre-init, unaligned storage, undersized and empty storage observed. Approved post-critical failure gate prevents later startup. |
| R04 — diagnostic removal | Removed all five named diagnostics/wrappers; audited code and build references. Internal validation still rejects a damaged header and reports `HEAP_ERROR_CORRUPTED`. |
| R05 — behavior | GCC matrix checks alignment, zeroed reuse, exact rounded accounting, first-fit reuse, splitting and full-span coalescing, exhaustion/recovery, zero/overflow and bad frees, callbacks and IRQ restoration. |
| R06 — boundaries | No heap header/state/init in kernel; existing compatibility hooks provided by interface. System device tests verify non-allocating caller-owned and allocating heap-owned handle flows. Standalone framework links no heap or kernel. |
| R07 — integration | Console source list migrated. Board providers, platform references, regression source lists and fiber guides audited. No old source paths under TimaOS. |
| R08 — behavioral tests | System matrix plus 12 separate startup cases and both framework variants PASS; no test-only heap interface. |
| R09 — regressions | Host GCC regressions, console heartbeat, direct registered fiber executable, H750 cross-build and F446 link smoke PASS. CTest runner did not launch; full F446 target and hardware runs NOT TESTED. Owner approved review with those limits disclosed. |
| R10 — evidence/scope | Baselines and commands below; implementation ID above. Final path/symbol and whitespace audit clean. No unrelated source, generated output, merge or closure. |

## Regression evidence

Linux x86-64 (`6.18.10-100.fc42.x86_64`), GCC `15.2.1` (Red Hat
`15.2.1-7`), GNU ld `2.44`, CMake `3.31.6`, Ninja `1.12.1` and Arm GNU
`14.2.1` (`14.2.Rel1`). Builds used fresh directories under a temporary
directory. Run the commands below from `timaos_v45/` at the stated revision
with Bash and a writable temporary directory `out`.

| Regression | Baseline | After change |
| --- | --- | --- |
| System: constructors / sections × polling / fiber × MAL cache on / off | 8 PASS (`system tests passed`, exit 0) | 8 PASS (same output) |
| Interface: split and legacy clock | Documented compile FAIL on stale test names; 2 PASS with test-only aliases | 2 PASS without aliases (`interface tests passed`, exit 0) |
| Framework: standalone and fiber | 2 PASS (`framework tests passed`, exit 0) | 2 PASS (same output) |
| C library | PASS (`C library tests passed`, exit 0) | PASS (same output) |
| Startup: both registries and link orders × valid / undersized / empty | New test not applicable | 12 PASS (`heap startup tests passed (...)`, exit 0) |
| Linux Release console, `BUILD_TESTING=ON` | PASS; heartbeat and direct fiber executable PASS | PASS; heartbeat and direct fiber executable PASS |
| Linux CTest runner | NOT RUN; IDE selected ticket folder | NOT RUN; same IDE routing failure after project selection. Generated CTest registration verified. |
| STM32H750 Release console | PASS: ELF/BIN/map; FLASH 17,668 B, RAM_D1 58,720 B | PASS: ELF/BIN/map; FLASH 17,640 B, RAM_D1 58,704 B |
| STM32F446 | Provider object and minimal startup/link smoke PASS with baseline warnings | Provider/heap objects and same startup/link smoke PASS; 32 KiB backing and critical entries verified |

### GCC system, interface, framework and library commands

Set `heap=system/heap.c` at the baseline and `heap=interface/heap.c` after
the change. The system matrix used this command for every combination:

```bash
for registry in constructors sections; do
  for mode in polling fiber; do
    flags=()
    if [[ $registry == sections ]]; then
      flags+=(-DUSE_SECTIONS -Wl,-T,system/tests/sections.ld)
    fi
    if [[ $mode == fiber ]]; then
      flags+=(-DUSE_FIBER -Ifiber fiber/fiber.c fiber/fiber_sync.c)
    fi
    for cache in 1 0; do
      bin="$out/system-$registry-$mode-$cache"
      gcc -std=c11 -Wall -Wextra -Werror -Isystem -Iinterface \
        -DMAL_ENABLE_SECTOR_CACHE="$cache" "${flags[@]}" \
        system/system.c system/device.c "$heap" interface/mass_mal.c \
        boards/host_linux/library/system_heap.c system/tests/system_test.c -o "$bin" &&
        timeout 20s "$bin" || exit
    done
  done
done
```

```bash
gcc -std=c11 -Wall -Wextra -Werror '-DDEV_PRINTK="/dev/test-console"' \
  -Isystem -Iinterface interface/debug.c interface/timer.c \
  interface/tests/interface_test.c system/system.c system/device.c "$heap" \
  boards/host_linux/library/system_heap.c -o "$out/interface"
timeout 20s "$out/interface"
timeout 20s "$out/interface" legacy-clock

framework=(framework/buffer.c framework/message.c framework/pipe.c framework/tests/framework_test.c)
gcc -std=c11 -Wall -Wextra -Werror -Iframework -Isystem "${framework[@]}" -o "$out/framework"
timeout 20s "$out/framework"
gcc -std=c11 -Wall -Wextra -Werror -Iframework -Isystem -DUSE_FIBER -Ifiber \
  "${framework[@]}" fiber/fiber.c fiber/fiber_sync.c "$heap" -o "$out/framework-fiber" # baseline only
timeout 20s "$out/framework-fiber"
gcc -std=c11 -Wall -Wextra -Werror -Isystem -Ic_lib c_lib/*.c c_lib/tests/libc_test.c -o "$out/libc"
timeout 20s "$out/libc"
```

For the post-change framework fiber command, use the [updated framework
procedure](../../../timaos_v45/framework/README.md#host-tests) (real
startup, wrapped generic hooks, no production instrumentation). For
startup, run the [interface startup matrix](../../../timaos_v45/interface/README.md#heap-startup-tests),
with each invocation bounded by `timeout 20s` in this verification. The
unaligned provider asserts the untouched prefix/suffix; the failure cases
assert the whole array remains unchanged and no post-critical phase runs.

The original interface baseline failed with, for example,
`error: implicit declaration of function ‘timer_Init’; did you mean ‘timer_init’?`.
The baseline retry added only these preprocessor aliases to that command;
the source change updates just the stale test calls, not the timer service:

```text
-Dtimer_Init=timer_init -Dtimer_get_US=timer_get_us -Dtimer_Now=timer_now
-Dtimer_Check=timer_check -Dtimer_Get_Counter=timer_get_counter
-Dtimer_Start=timer_start -Dtimer_Reload=timer_reload -Dtimer_Stop=timer_stop
-Dtimer_Expire=timer_expire -Dtimer_get_MS=timer_get_ms
```

### Linux and H750 console commands

```bash
cmake -S applications/console_test/cmake -B "$out/host" -G Ninja \
  -DTIMA_TARGET=host_linux -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
ninja -C "$out/host"
timeout 4s "$out/host/console_test"
timeout 10s "$out/host/tima_host_fiber_test"

cmake -S applications/console_test/cmake -B "$out/h750" -G Ninja \
  -DTIMA_TARGET=stm32h750 -DCMAKE_BUILD_TYPE=Release
ninja -C "$out/h750"
arm-none-eabi-nm -S "$out/h750/console_test.elf"
```

Representative output from both Linux revisions:

```text
Console test
counter = 0
counter = 1
counter = 2
[timeout exit 124, expected for the continuous heartbeat]
Linux fiber tests passed (100%)
[fiber executable exit 0]
```

The IDE CMake/CTest actions reported `Unable to configure the project` and
the log showed `Building folder: engineering-tickets`, not the console.
The generated test file in each fresh console build registered the tested
binary as `tima_host_fiber` with a 10-second timeout. Direct execution did
not verify the CTest runner.

The H750 baseline ELF had 0x8000 bytes of `system_heap` and 0x4200 bytes
of `fiber_heap_storage` plus two state objects. After the change `nm` showed
one local `heap`, one 0xc200-byte `system_heap` and the heap/timer critical
entries between `__list_start` and `__list_end`. The ELF cross-build did not
exercise execution on the microcontroller.

### F446 integration and link smoke

No complete F446 application build is provided by the imported tree. The
legacy fragment `make -n -f boards/stm32f446/make/make_nucleo446.rules all`
returned `No rule to make target 'all'` (exit 2); it also expects legacy
external paths and an obsolete GNU99 toolchain. No build/board logic was
changed to compensate. Verified descriptor retention and provider layout
by linking existing startup, CPU and NVIC sources with the current kernel
and heap using the original F446 linker script:

```bash
board=boards/stm32f446
arm_cc=$(readlink -f "$(type -P arm-none-eabi-gcc)")
"$arm_cc" -std=c11 -Wall -Wextra -Werror -Wno-error=unused-parameter \
  -mcpu=cortex-m4 -mthumb -DSTM32F446xx -DUSE_SECTIONS -DUSE_STDPERIPH_DRIVER \
  -Isystem -Iinterface -isystem "$board/CMSIS/Device" -isystem "$board/CMSIS/Include" \
  -isystem "$board/STM32F4xx_StdPeriph_Driver/inc" -I"$board/library" \
  -D_NO_DEBUG -ffunction-sections -fdata-sections -nostartfiles \
  --specs=nano.specs --specs=nosys.specs -Wl,--gc-sections,--print-memory-usage \
  -T"$board/library/STM32F446RETx_FLASH.ld" \
  "$board/library/startup_stm32f446xx.s" "$board/library/system_stm32f446.c" \
  "$board/library/cpu_driver.c" "$board/STM32F4xx_StdPeriph_Driver/src/misc.c" \
  applications/main.c system/system.c "$heap" -o "$out/f446-link-smoke.elf"
arm-none-eabi-nm -S "$out/f446-link-smoke.elf"
```

The baseline repeat took `system/` from the immutable baseline with
`git archive`; the remaining inputs were unchanged. Existing
`-Wunused-parameter` warnings remained in the CPU/startup C files. Linked
RAM was 98,332 B for both probes. The post-change ELF contained
`_list___call__cpu_critical_init`, `_list___call_heap_init`, and one
0x8000-byte `system_heap`. This is a minimal link, not a full board
application build or runtime test.

## Final audit and review limits

- The staged source diff was restricted to TimaOS and passed
  `git diff --cached --check`. Searches across TimaOS found no former heap
  paths, diagnostic symbols or kernel/H750 private heap owners, and
  `heap_t` occurred only in the interface implementation. No production
  framework module includes the heap or kernel header.
- The project owner approved submitting for `REVIEW` with CTest execution
  unverified and the directly executed fiber result clearly identified.
  Neither STM32 board was flashed or run; real mask/exception behavior,
  H750 stack reclaim on hardware and a full F446 application remain untested.
- Nothing was merged into `multi-fpga-reorg`; no Apple emulator/RTL,
  `host_common`, scheduler or unrelated production drivers were changed.