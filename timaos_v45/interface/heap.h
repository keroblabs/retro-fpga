#ifndef TIMA_HEAP_H
#define TIMA_HEAP_H

#include <stdint.h>

typedef void (*heap_handler_t)(uint8_t cause);

enum
{
    HEAP_ERROR_NO_MEMORY,
    HEAP_ERROR_CORRUPTED,
    HEAP_ERROR_INVALID
};

// Link exactly one board provider of this backing array and its size in bytes.
extern uint8_t system_heap[];
extern uint32_t system_heap_size;

// Error callbacks run under the heap guard. Do not block, yield or use this heap.
void heap_set_error_handler(heap_handler_t handler);

// The critical startup phase initializes the heap. Until then, or if the
// storage is unusable, both queries return zero and allocation fails.
uint32_t heap_in_use(void);
uint32_t heap_size(void);

// Allocations are zero-initialized and aligned for fundamental types.
void * heap_malloc(uint32_t size);
void heap_free(void * memory);

#endif // TIMA_HEAP_H
