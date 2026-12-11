#include "buffer.h"
#include "message.h"
#include "pipe.h"

#ifdef USE_FIBER
#include "fiber.h"
#include "fiber_board_port.h"
#include "heap.h"
#include "system.h"

#include <stddef.h>
#endif

#include <assert.h>

#ifdef USE_FIBER
static uint32_t irq_mask;
static bool_t switch_pending;
_Alignas(max_align_t) uint8_t system_heap[4096];
uint32_t system_heap_size = sizeof(system_heap);
static uint32_t idle_heap_used;
static _Alignas(FIBER_STACK_ALIGNMENT) uint8_t port_stack[FIBER_STACK_ALIGNMENT + FIBER_DEFAULT_STACK];
static bool_t port_stack_in_use;
static bool_t fail_context_setup;
static const fiber_cb_t * port_callbacks;

void fiber_port_init(uint32_t period_ms, fiber_cb_t * cb)
{
    (void)period_ms;
    assert(cb != NULL && cb->tick_isr != NULL && cb->sched_swap != NULL &&
           cb->current_is_terminating != NULL && cb->trampoline != NULL);
    port_callbacks = cb;
}

bool_t fiber_port_stack(stack_op_t operation, stack_data_t * stack_data)
{
    assert(stack_data != NULL);
    switch (operation)
    {
        case FIBER_STACK_INIT:
            assert(irq_mask && stack_data->stack_base != NULL);
            if (fail_context_setup) return FALSE;
            stack_data->stack_base = (uint8_t *)stack_data->stack_base + stack_data->stack_size;
            return TRUE;

        case FIBER_STACK_ALLOCATE:
            assert(!port_stack_in_use && stack_data->stack_size == FIBER_DEFAULT_STACK);
            port_stack_in_use = TRUE;
            stack_data->stack_base = port_stack + FIBER_STACK_ALIGNMENT;
            stack_data->allocation = port_stack;
            return TRUE;

        case FIBER_STACK_FREE:
            assert(irq_mask && port_stack_in_use && stack_data->allocation == port_stack &&
                   stack_data->stack_base == port_stack + FIBER_STACK_ALIGNMENT &&
                   stack_data->stack_size == FIBER_DEFAULT_STACK);
            port_stack_in_use = FALSE;
            *stack_data = (stack_data_t){0};
            return TRUE;

        default:
            return FALSE;
    }
}

uint32_t fiber_port_irq_lock(void)
{
    uint32_t previous = irq_mask;
    irq_mask = 1;
    return previous;
}

void fiber_port_irq_unlock(uint32_t previous)
{
    assert(irq_mask == 1);
    irq_mask = previous;
}

void fiber_port_request_switch(void)
{
    switch_pending = TRUE;
}

_Noreturn void fiber_port_fatal(uint32_t code)
{
    (void)code;
    abort();
}

static bool_t irqs_masked(void)
{
    return irq_mask != 0;
}
#else
static unsigned irq_depth;

void _cpu_disable_irq(void)
{
    ++irq_depth;
}

void _cpu_enable_irq(void)
{
    assert(irq_depth > 0);
    --irq_depth;
}

static bool_t irqs_masked(void)
{
    return irq_depth != 0;
}
#endif

static unsigned allocation_attempts;
static unsigned live_allocations;
static uint32_t last_allocation_size;
#ifdef USE_FIBER
// Keep observing the framework hook calls while linking the real service.
void * __real_sys_malloc(uint32_t size);
void __real_sys_free(void * ptr);
#define TEST_MALLOC __wrap_sys_malloc
#define TEST_FREE __wrap_sys_free
#else
static bool_t fail_allocation;
#define TEST_MALLOC sys_malloc
#define TEST_FREE sys_free
#endif

void * TEST_MALLOC(uint32_t size)
{
    assert(irqs_masked());
    ++allocation_attempts;
    last_allocation_size = size;
#ifdef USE_FIBER
    void * ptr = __real_sys_malloc(size);
#else
    if (fail_allocation) return NULL;

    void * ptr = malloc(size);
#endif
    if (ptr != NULL) ++live_allocations;
    return ptr;
}

void TEST_FREE(void * ptr)
{
    assert(irqs_masked() && live_allocations > 0);
    --live_allocations;
#ifdef USE_FIBER
    __real_sys_free(ptr);
#else
    free(ptr);
#endif
}

static void test_buffer_wrap(void)
{
    uint8_t storage[4];
    uint8_t data[] = {0xFF, 0x11, 0x22, 0x00};
    uint8_t unread[4] = {1, 1, 1, 1};
    buffer_data_t buffer;
    buffer_init(&buffer, storage, sizeof(storage));
    assert(buffer_is_empty(&buffer) && !buffer_is_full(&buffer));
    assert(buffer_read(&buffer) == 0);

    assert(buffer_write_buffer(&buffer, data, sizeof(data)) == sizeof(data));
    assert(buffer_is_full(&buffer) && buffer_get_size_in_use(&buffer) == 3);
    assert(buffer_read(&buffer) == 0x11);
    assert(buffer_get_size_in_use(&buffer) == 2);
    assert(buffer_write(&buffer, 0x33));
    assert(buffer_read_buffer(&buffer, unread, sizeof(unread)) == 3);
    assert(unread[0] == 0x22 && unread[1] == 0x00 && unread[2] == 0x33 && unread[3] == 1);
    assert(buffer_is_empty(&buffer) && buffer_get_size_in_use(&buffer) == 0);

    assert(buffer_write(&buffer, 0x44));
    buffer_init(&buffer, storage, 1);
    assert(!buffer_write(&buffer, 0x55));
    assert(buffer_read_buffer(&buffer, unread, sizeof(unread)) == 0);
    assert(buffer_is_empty(&buffer) && !buffer_is_full(&buffer));
}

static void test_message_queue(void)
{
    message_data_t queue;
    message_init(&queue);
    message_post(&queue, Message_Exit);
    assert(message_get(&queue) == Message_Exit);
    assert(message_get(&queue) == Message_Exit);
    message_remove(&queue);
    assert(message_read(&queue) == Message_NoMessage);

    for (uint16_t i = 1; i <= MESSAGE_MAX + 1; ++i)
    {
        message_post(&queue, i);
    }
    for (uint16_t i = 3; i <= MESSAGE_MAX + 1; ++i)
    {
        assert(message_get(&queue) == i);
    }
    assert(message_get(&queue) == Message_NoMessage);
    assert(message_get(NULL) == Message_NoMessage);
}

static void test_pipe_fifo_and_eviction(void)
{
    uint8_t first[] = {1};
    uint8_t second[] = {2, 3};
    uint8_t third[] = {4, 5, 6};
    void * evicted;
    uint32_t size;
    pipe_data_t pipe;
    assert(pipe_init(&pipe, 2));

    PIPE_CRITICAL_START();
    assert(pipe_is_empty(&pipe) && !pipe_is_full(&pipe));
    assert(pipe_send(&pipe, first, sizeof(first), &evicted) && evicted == NULL);
    assert(pipe_send(&pipe, second, sizeof(second), NULL));
    assert(pipe_is_full(&pipe) && live_allocations == 2);
    assert(pipe_send(&pipe, third, sizeof(third), &evicted) && evicted == first);
    assert(pipe_is_full(&pipe) && live_allocations == 2);
    assert(pipe_get(&pipe, &size) == second && size == sizeof(second));
    assert(live_allocations == 1);
    assert(pipe_get(&pipe, &size) == third && size == sizeof(third));
    assert(pipe_get(&pipe, &size) == NULL && size == 0 && pipe_is_empty(&pipe));
    assert(irqs_masked());
    PIPE_CRITICAL_END();
    assert(!irqs_masked());
    assert(live_allocations == 0);
}

#ifndef USE_FIBER
static void test_pipe_invalid_send(void)
{
    uint8_t data[] = {12, 34};
    uint8_t next = 56;
    void * evicted = data;
    pipe_data_t pipe;
    assert(pipe_init(&pipe, 1));
    assert(pipe_send(&pipe, data, sizeof(data), NULL));

    fail_allocation = TRUE;
    assert(!pipe_send(&pipe, &next, sizeof(next), &evicted) && evicted == NULL);
    fail_allocation = FALSE;
    assert(pipe_is_full(&pipe) && live_allocations == 1);
    assert(pipe_get(&pipe, NULL) == data);

    unsigned attempts = allocation_attempts;
    assert(!pipe_send(&pipe, NULL, sizeof(next), NULL));
    assert(!pipe_send(&pipe, &next, 0, NULL));
    assert(!pipe_init(&pipe, 0));
    assert(pipe_is_empty(&pipe) && pipe_is_full(&pipe));
    assert(!pipe_send(&pipe, &next, sizeof(next), NULL));
    assert(allocation_attempts == attempts && live_allocations == 0);
}
#endif

static void test_pipe_32bit_payload(void)
{
    static uint8_t data[UINT16_MAX + 1u];
    uint8_t small = 1;
    uint32_t size;
    pipe_data_t pipe;
    assert(pipe_init(&pipe, 1));
    assert(pipe_send(&pipe, &small, sizeof(small), NULL));
    uint32_t node_size = last_allocation_size;
    assert(pipe_send(&pipe, data, sizeof(data), NULL));
    assert(last_allocation_size == node_size && node_size < sizeof(data));
    assert(live_allocations == 1);
    assert(pipe_get(&pipe, &size) == data && size == sizeof(data));
    assert(live_allocations == 0);
}

#ifdef USE_FIBER
static bool_t exhaustion_reported;

static void report_heap_exhaustion(uint8_t cause)
{
    assert(cause == HEAP_ERROR_NO_MEMORY);
    assert(irqs_masked());
    exhaustion_reported = TRUE;
}

static void test_pipe_heap_exhaustion(void)
{
    uint8_t payloads[2] = {1, 2};
    pipe_data_t pipe;
    assert(pipe_init(&pipe, 2));
    assert(pipe_send(&pipe, &payloads[0], 1, NULL));

    // Hold the rest of the heap so allocation fails before the queue changes.
    uint32_t available = heap_size() - heap_in_use();
    void * rest = heap_malloc(available);
    assert(rest != NULL);
    heap_set_error_handler(report_heap_exhaustion);
    assert(heap_malloc(1) == NULL && exhaustion_reported && !irqs_masked());
    assert(!pipe_send(&pipe, &payloads[1], 1, NULL));
    assert(pipe_get(&pipe, NULL) == &payloads[0]);
    assert(pipe_is_empty(&pipe) && !irqs_masked());
    heap_set_error_handler(NULL);
    heap_free(rest);
    assert(heap_in_use() == idle_heap_used);
}

static void test_fiber_critical_sections(void)
{
    uint8_t storage[2];
    uint8_t payload = 1;
    buffer_data_t buffer;
    message_data_t messages;
    pipe_data_t pipe;
    buffer_init(&buffer, storage, sizeof(storage));
    message_init(&messages);
    assert(pipe_init(&pipe, 1));

    // Model a caller which has already masked interrupts.
    uint32_t previous = fiber_port_irq_lock();
    assert(buffer_write(&buffer, 42));
    message_post(&messages, Message_Redraw_Screen);
    assert(pipe_send(&pipe, &payload, sizeof(payload), NULL));
    assert(pipe_get(&pipe, NULL) == &payload);
    assert(irqs_masked());
    fiber_port_irq_unlock(previous);
    assert(!irqs_masked());

    fiber_critical_enter();
    assert(buffer_read(&buffer) == 42 && irqs_masked());
    assert(message_get(&messages) == Message_Redraw_Screen && irqs_masked());
    assert(pipe_get(&pipe, NULL) == NULL && irqs_masked());
    port_callbacks->tick_isr();
    assert(!switch_pending);
    fiber_critical_exit();
    assert(!irqs_masked());
    port_callbacks->tick_isr();
    assert(switch_pending);
    switch_pending = FALSE;
}

static void stack_test_worker(void * arg)
{
    (void)arg;
}

static void test_fiber_stack_ownership(void)
{
    static _Alignas(FIBER_STACK_ALIGNMENT) uint8_t caller_stack[FIBER_MIN_STACK];

    fail_context_setup = TRUE;
    assert(fiber_create(stack_test_worker, NULL, 0) == NULL && !port_stack_in_use);
    fail_context_setup = FALSE;

    fiber_t * owned = fiber_create(stack_test_worker, NULL, 0);
    assert(owned != NULL && port_stack_in_use);
    fiber_t * unowned = fiber_create_static(stack_test_worker, NULL, caller_stack, sizeof(caller_stack));
    assert(unowned != NULL && fiber_destroy(unowned) == FIBER_OK);
    assert(fiber_destroy(owned) == FIBER_OK && port_stack_in_use);

    uint32_t previous = fiber_port_irq_lock();
    (void)port_callbacks->sched_swap(NULL);
    fiber_port_irq_unlock(previous);
    assert(!port_stack_in_use && fiber_is_main(fiber_self()));
}
#endif

#ifdef USE_FIBER
static bool_t tests_ran;
#endif

static void run_tests(void)
{
#ifdef USE_FIBER
    assert(heap_size() == sizeof(system_heap) && fiber_is_main(fiber_self()));
    idle_heap_used = heap_in_use();
    test_fiber_critical_sections();
    test_fiber_stack_ownership();
    test_pipe_heap_exhaustion();
#endif
    pipe_global_init();
    test_buffer_wrap();
    test_message_queue();
    test_pipe_fifo_and_eviction();
#ifndef USE_FIBER
    test_pipe_invalid_send();
#endif
    test_pipe_32bit_payload();
#ifdef USE_FIBER
    assert(heap_in_use() == idle_heap_used);
    tests_ran = TRUE;
    System_PowerDown();
#endif
    assert(!irqs_masked() && live_allocations == 0);
}

#ifdef USE_FIBER
DECLARE_INIT_APPLICATION_SECTION(run_tests);
#endif

int main(void)
{
#ifdef USE_FIBER
    system_Startup();
    assert(tests_ran);
#else
    run_tests();
#endif
    puts("framework tests passed");
    return 0;
}
