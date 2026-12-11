#include "heap.h"

#include <stddef.h>

_Alignas(max_align_t) uint8_t system_heap[32768u];
uint32_t system_heap_size = sizeof(system_heap);
