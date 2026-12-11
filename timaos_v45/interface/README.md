# Interface services

- [Heap](heap.h) is a singleton. Link `interface/heap.c` and exactly one
  provider of `system_heap` and `system_heap_size`: [Linux](../boards/host_linux/library/system_heap.c),
  [STM32H7](../boards/stm32h7/library/system_heap.c), or the
  [STM32F446 CPU driver](../boards/stm32f446/library/cpu_driver.c).
  The service aligns the buffer during `SYSTEM_INIT_CRITICAL`, after
  power-up. Use the heap after that phase. Before initialization or with
  unusable storage the size and usage are zero, and allocation fails without
  fallback storage. Allocations are zeroed and fundamentally aligned.
  Invalid or repeated frees leave the heap unchanged. `USE_FIBER` enables
  nestable fiber critical sections; polling builds use the platform IRQ
  hooks. Error callbacks run with the heap guarded and must not block, yield
  or call the heap. `MMALLOC` and `MFREE` keep using the generic hooks.
- [Debug](debug.h) uses `DEV_PRINTK` from the build configuration. One caller
  at a time formats or accesses the console, without masking interrupts.
  Concurrent or recursive calls do not wait. Check the return value if the
  caller must detect a busy console or short write. Do not log from ISRs.
- [Timer](timer.h) uses `/dev/timer0` for milliseconds and `/dev/timer1` for
  microseconds. A legacy driver can provide both values on `/dev/timer0`
  using the requested read size. `/dev/rtc0` is optional. Software timers use
  the monotonic millisecond clock, not the RTC, and support periods up to
  `TIMER_MAX_PERIOD_MS` with wraparound.
- [MAL](mass_mal.h) is an optional service. Applications that need it add
  `interface/mass_mal.c` to their source list. MAL looks up drivers through
  the kernel, where drivers register independently of the service.
  MAL registers its cache reset during device startup. It caches the
  most recent aligned, single-sector read, keyed by LUN and full byte address.
  Overlapping writes invalidate the cache even when the driver reports failure.
  Compile with `-DMAL_ENABLE_SECTOR_CACHE=0` to remove the cache and its buffer.
  Serialize I/O to the same backing medium; driver callbacks run outside the
  cache's critical section and may block.

## Host regression tests

Run from the TimaOS root. The test uses the real system registry and
device dispatch with test console and clock drivers:

```sh
gcc -std=c11 -Wall -Wextra -Werror -DDEV_PRINTK='"/dev/test-console"' \
  -Iinterface -Isystem \
  interface/debug.c interface/heap.c interface/timer.c interface/tests/interface_test.c \
  system/system.c system/device.c \
  boards/host_linux/library/system_heap.c -o /tmp/tima-interface-test
/tmp/tima-interface-test
/tmp/tima-interface-test legacy-clock
```

### Heap startup tests

These hosted tests use GNU GCC and ld. The test link offsets the backing
array by one byte to exercise alignment and size trimming. Each invocation
boots once. Test both registry modes and both relative callback orders:

```sh
for registry in constructors sections; do
  flags=()
  if [[ $registry == sections ]]; then
    flags+=(-DUSE_SECTIONS -Wl,-T,system/tests/sections.ld)
  fi
  for order in before after; do
    sources=(interface/tests/heap_startup_test.c interface/heap.c)
    if [[ $order == after ]]; then
      sources=(interface/heap.c interface/tests/heap_startup_test.c)
    fi
    gcc -std=c11 -Wall -Wextra -Werror -D_NO_DEBUG -Isystem -Iinterface \
      "${flags[@]}" "${sources[@]}" system/system.c \
      -Wl,--defsym=system_heap=heap_test_storage+1 \
      -o "/tmp/tima-heap-startup-$registry-$order" || exit
    for storage in valid undersized empty; do
      "/tmp/tima-heap-startup-$registry-$order" "$order" "$storage" || exit
    done
  done
done
```
