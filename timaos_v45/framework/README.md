# Framework

Use Allman braces, four-space indentation without tabs, and a space before
control-statement parentheses (`if (ready)`), but none before function
parentheses (`pipe_is_empty(pipe)`). The directory-local `.clang-format` encodes
this style while allowing a one-line guard such as `if (pipe == NULL) return;`.

## Queues

- [Pipe](pipe.h) is a FIFO of caller-owned payload pointers and byte lengths.
  `pipe_send()` allocates a private list node from the generic heap, not a
  copy of the payload. When full, it drops the oldest node and, if requested,
  returns that payload pointer to the caller. Allocation failure leaves the
  queue unchanged. `pipe_get()` removes and frees the oldest node, then
  returns the original payload pointer and optionally its length.
  Keep payload storage valid until read or evicted; the pipe never frees it.
  Request the evicted pointer if you need it to reclaim the payload.
  `pipe_global_init()` needs no setup with the interface heap. Drain with
  `pipe_get()` before reinitializing the pipe or releasing the descriptor.
- [Byte buffer](buffer.h) uses only caller-owned storage. It reserves one
  slot, replaces the oldest unread byte on overflow, and reports unread
  bytes through `buffer_get_size_in_use()`. Bulk operations are not atomic
  across bytes. A bulk read returns the number read, including zero bytes
  stored as data.

## Critical sections

Fiber is the only multithread backend. Compile with `USE_FIBER` and include the
[fiber sources](../fiber/fiber.cmake) and the target's fiber port. Use the same
setting for the system and heap so pipe send/get cannot interrupt an
in-progress heap allocation or free. System startup initializes fiber before
device and application initialization. With fiber, `SYSTEM_EVENTS()` dispatches
process callbacks on the main fiber and then yields; a worker only yields.
Standalone builds without `USE_FIBER` keep polling.

Each module uses its own `*_CRITICAL_START()` / `*_CRITICAL_END()` pair,
prefixed with `PIPE`, `MESSAGE`, or `BUFFER`. With `USE_FIBER` they call
`fiber_critical_enter()` and `fiber_critical_exit()` from
[fiber.h](../fiber/fiber.h). Without it, they default to `DI()`/`EI()`. To reuse
a module on another platform, define both macros before including its header.

On the single-core STM32H7 fiber port, normal maskable IRQ handlers can use
these queues. The final exit restores the previous interrupt mask; PendSV
cannot switch fibers inside the critical section or preempt an IRQ using the
default priorities. Do not call the queue APIs from NMI or fault handlers.
The legacy non-fiber IRQ hooks do not necessarily preserve the previous
mask. Make sure the allocator behind `MMALLOC`/`MFREE` is ready before using
the pipe. Pipe send/get still
allocate or free nodes, and send/fullness checks scan the list. Keep
ISR-facing pipes short and measure the worst-case latency; use a preallocated
byte buffer if the IRQ has a tight deadline.

The board UART, CAN, Wi-Fi and socket code still needs to migrate from the
retired APIs. The optional STM32F446 stepper now uses a fiber but still needs
its board-specific hardware headers and a fiber port for that target.

## Host tests

Run the framework regression tests from the TimaOS root:

```sh
cc -std=c11 -Wall -Wextra -Werror \
  -Iframework -Isystem \
  framework/buffer.c framework/message.c framework/pipe.c \
  framework/tests/framework_test.c \
  -o /tmp/tima-framework-test
/tmp/tima-framework-test
```

This command tests the standalone hooks without linking the kernel or heap.
To test the real fiber runtime and registered interface heap with a host
model of the interrupt mask:

```sh
cc -std=c11 -Wall -Wextra -Werror -D_NO_DEBUG -DUSE_FIBER \
  -Iframework -Isystem -Iinterface -Ifiber \
  framework/buffer.c framework/message.c framework/pipe.c \
  framework/tests/framework_test.c fiber/fiber.c fiber/fiber_sync.c \
  system/system.c interface/heap.c -Wl,--wrap=sys_malloc,--wrap=sys_free \
  -o /tmp/tima-framework-fiber-test
/tmp/tima-framework-fiber-test
```

The linker wraps the generic hooks so tests can observe allocation and
release without changing the framework. Host tests do not exercise actual
interrupt entry or the board's peripherals.
