#include "heap.h"

#include <stddef.h>

#ifdef USE_FIBER
#include "fiber_config.h"

#ifndef FIBER_HEAP_SIZE
#define FIBER_HEAP_SIZE (FIBER_MAX * (FIBER_DEFAULT_STACK + 64u))
#endif

// Reuse the former stack arena's RAM in the shared heap, without a separate pool.
#define SYSTEM_HEAP_SIZE (32768u + FIBER_HEAP_SIZE)
#else
#define SYSTEM_HEAP_SIZE 32768u
#endif

_Alignas(max_align_t) uint8_t system_heap[SYSTEM_HEAP_SIZE];
uint32_t system_heap_size = sizeof(system_heap);
