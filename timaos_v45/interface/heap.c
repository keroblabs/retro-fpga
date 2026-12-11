#include "heap.h"
#include "system.h"

#include <stddef.h>

#ifdef USE_FIBER
#include "fiber.h"
#define HEAP_CRITICAL_START() fiber_critical_enter()
#define HEAP_CRITICAL_END() fiber_critical_exit()
#else
#define HEAP_CRITICAL_START() DI()
#define HEAP_CRITICAL_END() EI()
#endif

typedef struct
{
    uint8_t * memory;
    uint32_t size;
    uint32_t used;
    heap_handler_t error_hdl;
} heap_t;

static heap_t heap;

typedef struct
{
    uint32_t signature;
    uint32_t size;
} heap_header_t;

#define HEAP_ALIGNMENT ((uint32_t) _Alignof(max_align_t))
#define HEAP_HEAD_SIZE                                                                             \
    (((uint32_t)sizeof(heap_header_t) + HEAP_ALIGNMENT - 1u) & ~(HEAP_ALIGNMENT - 1u))
#define HEAP_MIN_BLOCK_SIZE (HEAP_HEAD_SIZE + HEAP_ALIGNMENT)
#define HEAP_FREE_BLOCK 0xF460u
#define HEAP_USED_BLOCK 0x03E0u

static void heap_report(const heap_t * heap, uint8_t cause)
{
    if (heap->error_hdl != NULL) heap->error_hdl(cause);
}

static heap_header_t * heap_block_at(const heap_t * heap, uint32_t offset)
{
    uint32_t remaining = heap->size - offset;
    if (remaining < HEAP_MIN_BLOCK_SIZE) return NULL;

    heap_header_t * block = (heap_header_t *)(heap->memory + offset);
    if ((block->signature != HEAP_FREE_BLOCK && block->signature != HEAP_USED_BLOCK) ||
        block->size < HEAP_ALIGNMENT || block->size % HEAP_ALIGNMENT != 0 ||
        block->size > remaining - HEAP_HEAD_SIZE)
    {
        return NULL;
    }
    return block;
}

static void heap_init(void)
{
    uint32_t padding = (uint32_t)((0u - (uintptr_t)system_heap) & (HEAP_ALIGNMENT - 1u));
    if (system_heap_size < padding) return;
    uint32_t size = (system_heap_size - padding) & ~(HEAP_ALIGNMENT - 1u);
    if (size < HEAP_MIN_BLOCK_SIZE) return;

    heap.memory = system_heap + padding;
    heap.size = size;
    heap.used = HEAP_HEAD_SIZE;
    heap_header_t * first = (heap_header_t *)heap.memory;
    *first = (heap_header_t){HEAP_FREE_BLOCK, size - HEAP_HEAD_SIZE};
}
DECLARE_INIT_CRITICAL_SECTION(heap_init);

void heap_set_error_handler(heap_handler_t handler)
{
    HEAP_CRITICAL_START();
    heap.error_hdl = handler;
    HEAP_CRITICAL_END();
}

uint32_t heap_in_use(void)
{
    HEAP_CRITICAL_START();
    uint32_t used = heap.used;
    HEAP_CRITICAL_END();
    return used;
}

uint32_t heap_size(void)
{
    return heap.size;
}

static heap_header_t * heap_reserve(heap_t * heap, uint32_t size)
{
    for (uint32_t offset = 0; offset < heap->size;)
    {
        heap_header_t * block = heap_block_at(heap, offset);
        if (block == NULL)
        {
            heap_report(heap, HEAP_ERROR_CORRUPTED);
            return NULL;
        }
        if (block->signature == HEAP_FREE_BLOCK && block->size >= size)
        {
            uint32_t rest = block->size - size;
            if (rest >= HEAP_MIN_BLOCK_SIZE)
            {
                heap_header_t * next =
                    (heap_header_t *)(heap->memory + offset + HEAP_HEAD_SIZE + size);
                *next = (heap_header_t){HEAP_FREE_BLOCK, rest - HEAP_HEAD_SIZE};
                block->size = size;
                heap->used += HEAP_HEAD_SIZE;
            }
            block->signature = HEAP_USED_BLOCK;
            heap->used += block->size;
            return block;
        }
        offset += HEAP_HEAD_SIZE + block->size;
    }

    heap_report(heap, HEAP_ERROR_NO_MEMORY);
    return NULL;
}

void * heap_malloc(uint32_t size)
{
    HEAP_CRITICAL_START();
    if (size == 0 || size > UINT32_MAX - (HEAP_ALIGNMENT - 1u))
    {
        heap_report(&heap, HEAP_ERROR_INVALID);
        HEAP_CRITICAL_END();
        return NULL;
    }
    uint32_t aligned_size = (size + HEAP_ALIGNMENT - 1u) & ~(HEAP_ALIGNMENT - 1u);
    heap_header_t * block = heap_reserve(&heap, aligned_size);
    HEAP_CRITICAL_END();
    if (block == NULL) return NULL;

    // The reserved payload is private until heap_malloc returns it.
    return memset((uint8_t *)block + HEAP_HEAD_SIZE, 0, block->size);
}

static void heap_release(heap_t * heap, const void * memory)
{
    uintptr_t address = (uintptr_t)memory;
    uintptr_t base = (uintptr_t)heap->memory;
    if (address < base || address - base < HEAP_HEAD_SIZE || address - base >= heap->size ||
        address % HEAP_ALIGNMENT != 0)
    {
        heap_report(heap, HEAP_ERROR_INVALID);
        return;
    }

    uint32_t target = (uint32_t)(address - base) - HEAP_HEAD_SIZE;
    heap_header_t * previous = NULL;
    for (uint32_t offset = 0; offset <= target;)
    {
        heap_header_t * block = heap_block_at(heap, offset);
        if (block == NULL)
        {
            heap_report(heap, HEAP_ERROR_CORRUPTED);
            return;
        }

        uint32_t next_offset = offset + HEAP_HEAD_SIZE + block->size;
        if (offset == target)
        {
            if (block->signature == HEAP_FREE_BLOCK) break;

            heap_header_t * next = NULL;
            if (next_offset < heap->size)
            {
                next = heap_block_at(heap, next_offset);
                if (next == NULL)
                {
                    heap_report(heap, HEAP_ERROR_CORRUPTED);
                    return;
                }
            }

            block->signature = HEAP_FREE_BLOCK;
            heap->used -= block->size;
            if (next != NULL && next->signature == HEAP_FREE_BLOCK)
            {
                block->size += HEAP_HEAD_SIZE + next->size;
                heap->used -= HEAP_HEAD_SIZE;
            }
            if (previous != NULL && previous->signature == HEAP_FREE_BLOCK)
            {
                previous->size += HEAP_HEAD_SIZE + block->size;
                heap->used -= HEAP_HEAD_SIZE;
            }
            return;
        }
        previous = block;
        offset = next_offset;
    }

    heap_report(heap, HEAP_ERROR_INVALID);
}

void heap_free(void * memory)
{
    HEAP_CRITICAL_START();
    if (memory != NULL)
    {
        heap_release(&heap, memory);
    }
    else
    {
        heap_report(&heap, HEAP_ERROR_INVALID);
    }
    HEAP_CRITICAL_END();
}

void * sys_malloc(uint32_t size)
{
    return heap_malloc(size);
}

void sys_free(void * ptr)
{
    heap_free(ptr);
}

uint32_t sys_heap_total(void)
{
    return heap_size();
}

uint32_t sys_heap_used(void)
{
    return heap_in_use();
}
