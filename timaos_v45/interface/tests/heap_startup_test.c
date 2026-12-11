#include "heap.h"
#include "system.h"

#include <assert.h>
#include <stddef.h>

// The test link defines system_heap as heap_test_storage + 1.
_Alignas(max_align_t) uint8_t heap_test_storage[259];
uint32_t system_heap_size;

static uint32_t configured_size;
static uint32_t expected_size;
static bool_t critical_after_heap;
static unsigned phase;
static unsigned irq_depth;
static uint8_t last_error;
static unsigned errors;

void _cpu_disable_irq(void)
{
    irq_depth++;
}

void _cpu_enable_irq(void)
{
    assert(irq_depth > 0);
    irq_depth--;
}

static void report_error(uint8_t cause)
{
    assert(irq_depth > 0);
    last_error = cause;
    errors++;
}

static void check_inactive_heap(void)
{
    unsigned previous_errors = errors;
    assert(heap_size() == 0 && heap_in_use() == 0);
    assert(heap_malloc(1) == NULL && last_error == HEAP_ERROR_NO_MEMORY);
    heap_free(system_heap);
    assert(last_error == HEAP_ERROR_INVALID && errors == previous_errors + 2 && irq_depth == 0);
}

static void powerup(void)
{
    assert(++phase == 1 && system_heap_size == 0);
    check_inactive_heap();
    system_heap_size = configured_size;
}
DECLARE_INIT_POWERUP_SECTION(powerup);

static void critical_observer(void)
{
    assert(++phase == 2);
    assert(heap_size() == (critical_after_heap ? expected_size : 0));
}
DECLARE_INIT_CRITICAL_SECTION(critical_observer);

static void debug_ready(void)
{
    assert(++phase == 3 && expected_size != 0 && heap_size() == expected_size);
}
DECLARE_INIT_DEBUG_SECTION(debug_ready);

static void verify_usable_storage(void)
{
    assert(++phase == 4);
    const uint32_t alignment = _Alignof(max_align_t);
    const uint32_t initial = heap_in_use();
    assert(initial > 0 && initial < expected_size);
    uint8_t * memory = heap_malloc(expected_size - initial);
    assert(memory == heap_test_storage + alignment + initial);
    assert((uintptr_t)memory % alignment == 0);
    assert(memory[0] == 0 && memory[expected_size - initial - 1u] == 0);
    heap_free(memory);
    assert(heap_in_use() == initial);

    for (uint32_t i = 0; i < alignment; i++) assert(heap_test_storage[i] == 0xA5);
    for (uint32_t i = alignment + expected_size; i < sizeof(heap_test_storage); i++)
    {
        assert(heap_test_storage[i] == 0xA5);
    }

    // Damage and then restore the first block using only the backing provider.
    uint8_t header[sizeof(heap_test_storage)];
    memcpy(header, heap_test_storage + alignment, initial);
    memset(heap_test_storage + alignment, 0, initial);
    assert(heap_malloc(1) == NULL && last_error == HEAP_ERROR_CORRUPTED);
    assert(heap_in_use() == initial && irq_depth == 0);
    memcpy(heap_test_storage + alignment, header, initial);
    memory = heap_malloc(expected_size - initial);
    assert(memory != NULL);
    heap_free(memory);
    assert(heap_in_use() == initial);
    System_PowerDown();
}
DECLARE_INIT_APPLICATION_SECTION(verify_usable_storage);

int main(int argc, char ** argv)
{
    assert(argc == 3);
    assert(strcmp(argv[1], "before") == 0 || strcmp(argv[1], "after") == 0);
    critical_after_heap = strcmp(argv[1], "after") == 0;
    const uint32_t alignment = _Alignof(max_align_t);
    assert((uintptr_t)system_heap % alignment == 1u);

    if (strcmp(argv[2], "valid") == 0)
    {
        configured_size = sizeof(heap_test_storage) - 1u;
        expected_size = (sizeof(heap_test_storage) - alignment) & ~(alignment - 1u);
    }
    else if (strcmp(argv[2], "undersized") == 0)
    {
        configured_size = 2u * alignment - 1u; // After alignment, no room for both header and payload.
    }
    else
    {
        assert(strcmp(argv[2], "empty") == 0);
    }

    memset(heap_test_storage, 0xA5, sizeof(heap_test_storage));
    heap_set_error_handler(report_error);
    check_inactive_heap();
    system_Startup();

    if (expected_size == 0)
    {
        assert(phase == 2); // No debug or application callbacks after failure.
        check_inactive_heap();
        for (size_t i = 0; i < sizeof(heap_test_storage); i++) assert(heap_test_storage[i] == 0xA5);
    }
    else
    {
        assert(phase == 4 && errors == 5);
    }
    assert(irq_depth == 0);
    printf("heap startup tests passed (%s, %s)\n", argv[1], argv[2]);
    return 0;
}