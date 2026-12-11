#include "system.h"
#include "debug.h"
#include "heap.h"
#include "mass_mal.h"

#include <assert.h>
#include <stddef.h>

int debug_printk(const char * format, ...)
{
    (void)format;
    return 0;
}

#ifdef USE_FIBER
#include "fiber.h"
#include "fiber_board_port.h"

static uint32_t irq_mask;
static unsigned switch_requests;

void fiber_port_init(uint32_t period_ms, fiber_cb_t * cb)
{
    assert(period_ms == DEFAULT_PREEMPTION_TIME_MS);
    assert(cb != NULL && cb->tick_isr != NULL && cb->sched_swap != NULL &&
           cb->current_is_terminating != NULL && cb->trampoline != NULL);
}

bool_t fiber_port_stack(stack_op_t operation, stack_data_t * stack_data)
{
    assert(stack_data != NULL);
    switch (operation)
    {
        case FIBER_STACK_INIT:
            stack_data->stack_base = (uint8_t *)stack_data->stack_base + stack_data->stack_size;
            return TRUE;

        case FIBER_STACK_ALLOCATE:
        {
            void * allocation = malloc(stack_data->stack_size);
            if (allocation == NULL) return FALSE;
            stack_data->stack_base = allocation;
            stack_data->allocation = allocation;
            return TRUE;
        }

        case FIBER_STACK_FREE:
            free(stack_data->allocation);
            *stack_data = (stack_data_t){0};
            return TRUE;

        default:
            return FALSE;
    }
}

uint32_t fiber_port_irq_lock(void)
{
    uint32_t saved = irq_mask;
    irq_mask = 1;
    return saved;
}

void fiber_port_irq_unlock(uint32_t saved)
{
    assert(irq_mask == 1);
    irq_mask = saved;
}

void fiber_port_request_switch(void)
{
    switch_requests++;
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
    irq_depth++;
}

void _cpu_enable_irq(void)
{
    assert(irq_depth > 0);
    irq_depth--;
}

static bool_t irqs_masked(void)
{
    return irq_depth != 0;
}
#endif

static unsigned heap_errors;
static uint8_t heap_error;

static void heap_error_handler(uint8_t cause)
{
    assert(irqs_masked());
    heap_error = cause;
    heap_errors++;
}

static void test_heap(void)
{
    uint8_t foreign;
    const uint32_t alignment = _Alignof(max_align_t);
    const uint32_t requested = alignment + 1u;
    const uint32_t initial = heap_in_use();
    uint8_t * allocations[120];
    heap_set_error_handler(heap_error_handler);
    assert(initial > 0 && !irqs_masked());

    for (size_t i = 0; i < sizeof(allocations) / sizeof(allocations[0]); i++)
    {
        allocations[i] = heap_malloc(requested);
        assert(allocations[i] != NULL && (uintptr_t)allocations[i] % alignment == 0);
        for (uint32_t j = 0; j < requested; j++) assert(allocations[i][j] == 0);
    }
    uint32_t used = heap_in_use();
    assert(used == initial + (sizeof(allocations) / sizeof(allocations[0])) *
                              (initial + 2u * alignment));
    assert(sys_heap_used() == used && !irqs_masked());

    heap_free(&foreign);
    heap_free(allocations[0] + 1);
    heap_free(allocations[0] + alignment);
    heap_free(NULL);
    assert(heap_malloc(0) == NULL && heap_malloc(UINT32_MAX) == NULL);
    assert(heap_errors == 6 && heap_error == HEAP_ERROR_INVALID && heap_in_use() == used);

    memset(allocations[0], 0xA5, requested);
    heap_free(allocations[0]);
    uint8_t * reused = heap_malloc(requested);
    assert(reused == allocations[0] && heap_in_use() == used);
    for (uint32_t i = 0; i < requested; i++) assert(reused[i] == 0);

#ifdef USE_FIBER
    uint32_t saved = fiber_port_irq_lock();
    fiber_critical_enter();
#else
    DI();
#endif
    // Free alternating blocks first, then fill the gaps to coalesce both neighbors.
    for (size_t start = 0; start < 2; start++)
    {
        for (size_t i = start; i < sizeof(allocations) / sizeof(allocations[0]); i += 2)
        {
            heap_free(allocations[i]);
            assert(irqs_masked());
        }
    }
#ifdef USE_FIBER
    fiber_critical_exit();
    assert(irqs_masked());
    fiber_port_irq_unlock(saved);
#else
    EI();
#endif
    assert(!irqs_masked() && heap_in_use() == initial);
    heap_free(allocations[0]);
    assert(heap_errors == 7 && heap_error == HEAP_ERROR_INVALID && heap_in_use() == initial);

    void * all = heap_malloc(heap_size() - initial);
    assert(all != NULL && heap_in_use() == heap_size() && heap_malloc(1) == NULL);
    assert(heap_errors == 8 && heap_error == HEAP_ERROR_NO_MEMORY && !irqs_masked());
    heap_free(all);
    all = heap_malloc(heap_size() - initial);
    assert(all != NULL);
    heap_free(all);
    heap_set_error_handler(NULL);
    assert(heap_in_use() == initial && !irqs_masked());
}

static unsigned callbacks;
static uint32_t opened_index;
static uint32_t closed_index;
static uint32_t bytes_available;

static void test_device_init(uint32_t index)
{
    opened_index = index;
}

static void test_device_close(uint32_t index)
{
    closed_index = index;
}

static bool_t test_device_validate(uint32_t index)
{
    return index == 0 || index == 12;
}

static uint32_t test_device_index(uint32_t index)
{
    return index + 1u;
}

static int test_device_param(char * parameter)
{
    return strcmp(parameter, "?192.168.1.2:1200") == 0 ? 5 : -1;
}

static uint32_t test_device_ioctl(uint32_t index, uint32_t param, void * data)
{
    (void)index;
    if (param == DEVICE_GET_RUNTIME_VALUE + 1u)
    {
        *(uint32_t *)data = SOCKET_FAIL_OPEN;
    }
    return param == DEVICE_IS_TX_BUSY;
}

static int test_byte_read(uint32_t index, uint8_t data)
{
    (void)index;
    (void)data;
    if (bytes_available == 0) return -1;
    bytes_available--;
    return 0xA5;
}

static int test_byte_write(uint32_t index, uint8_t data)
{
    (void)index;
    return data == 0 ? -1 : 0;
}

static const device_data_t byte_device = {.name = "byte*",
                                          .init = test_device_init,
                                          .disable = test_device_close,
                                          .update_index = test_device_index,
                                          .validate = test_device_validate,
                                          .io_ctrl = test_device_ioctl,
                                          .dev_mode = DEV_MODE_BYTE,
                                          .rx_channel = test_byte_read,
                                          .tx_channel = test_byte_write};
DECLARE_DEVICE_SECTION(byte_device);

static const device_data_t param_device = {.name = "socket?",
                                           .init = test_device_init,
                                           .get_index = test_device_param,
                                           .io_ctrl = test_device_ioctl};
DECLARE_DEVICE_SECTION(param_device);

static const unsigned test_api = 73;
SYSTEM_DRIVER_DEFINE(unsigned, test_api, api, "api", NULL);

static void test_devices(void)
{
    const uint32_t idle_heap = sys_heap_used();
    device_t handle;
    assert(device_open_ex("/dev/byte12", &handle));
    assert(opened_index == 13 && handle.device_index == 13);
    assert(device_is_tx_pending(&handle) == 1);

    static uint8_t bytes[UINT16_MAX + 2u];
    bytes_available = sizeof(bytes);
    assert(device_read_buffer(&handle, bytes, sizeof(bytes)) == sizeof(bytes));
    assert(bytes[0] == 0xA5 && bytes[sizeof(bytes) - 1u] == 0xA5);
    assert(device_read(&handle) == 0);
    bytes[0] = 1;
    bytes[1] = 0;
    assert(device_write_buffer(&handle, bytes, 2) == 1);
    device_close(&handle);
    assert(closed_index == 13 && handle.device_ptr == NULL && sys_heap_used() == idle_heap);

    assert(!device_open_ex("/dev/byte12x", &handle));
    assert(!device_open_ex("/dev/byte4294967296", &handle));
    assert(!device_open_ex("/dev/byte", &handle));
    assert(device_read_buffer(NULL, bytes, 1) == 0);
    assert(device_write_buffer(&handle, NULL, 1) == 0);

    char long_url[160];
    memset(long_url, 'a', sizeof(long_url) - 1u);
    long_url[sizeof(long_url) - 1u] = '\0';
    assert(device_socket_open_url(long_url, 1200) == NULL);
    uint8_t ip[] = {192, 168, 1, 2};
    device_t * socket = device_socket_open(ip, 1200);
    assert(socket != NULL && opened_index == 5);
    assert(device_socket_accept(socket) == NULL);
    device_close(socket);

    device_t * api_handle = device_open("/dev/api");
    assert(api_handle != NULL && sys_heap_used() > idle_heap);
    unsigned * api_out = NULL;
    device_ioctrl(api_handle, DEVICE_GET_API, &api_out);
    assert(api_out == &test_api);
    assert(device_ioctrl(api_handle, DEVICE_GET_API, NULL) == 0);
    device_close(api_handle);
    assert(sys_heap_used() == idle_heap);
}

static unsigned storage_reads;
static unsigned storage_writes;
static uint8_t storage_byte;
static uint64_t storage_address;

static int storage_init(void)
{
    return 0;
}

static int storage_read(uint64_t address, uint8_t * data, uint32_t size)
{
    storage_reads++;
    storage_address = address;
    memset(data, storage_byte, size);
    return 0;
}

static int storage_write_failing(uint64_t address, uint8_t * data, uint32_t size)
{
    assert(size > 0);
    storage_writes++;
    storage_address = address;
    storage_byte = data[0];
    return 65536; // A nonzero backend error must not truncate to success.
}

static const msd_driver_t storage = {.name = "storage",
                                     .init = storage_init,
                                     .write_block = storage_write_failing,
                                     .read_block = storage_read,
                                     .addr_offset = 512,
                                     .is_mount = TRUE};
DECLARE_STORAGE_DEVICE_SECTION(storage);

static void test_storage(void)
{
    uint8_t data[512];
    uint8_t tiny[4];
    uint8_t lun = MAL_GetLun("storage");
    assert(system_Get_Storage_Driver(0) == &storage && system_Get_Storage_Driver(1) == NULL);
    assert(lun != LUN_NOT_FOUND && MAL_GetLun(NULL) == LUN_NOT_FOUND);
    assert(MAL_Init(lun) == MAL_OK);
    assert(MAL_Read(lun, 0, data, sizeof(data)) == MAL_OK && storage_address == 512);
    assert(MAL_Read(lun, 0, data, sizeof(data)) == MAL_OK);
    assert(storage_reads == (MAL_ENABLE_SECTOR_CACHE ? 1u : 2u));

    assert(MAL_Read(lun, 4, tiny, sizeof(tiny)) == MAL_OK && storage_address == 516);
    assert(MAL_Read(lun, 512, data, sizeof(data)) == MAL_OK && storage_address == 1024);
    unsigned reads = storage_reads;
    assert(MAL_Read(lun, 0, data, sizeof(data)) == MAL_OK && storage_reads == reads + 1);

    tiny[0] = 0x5A;
    assert(MAL_Write(lun, 4, tiny, sizeof(tiny)) == MAL_FAIL && storage_writes == 1);
    assert(MAL_Read(lun, 0, data, sizeof(data)) == MAL_OK && data[0] == 0x5A);
    assert(MAL_Read(lun, (UINT64_C(1) << 41), data, sizeof(data)) == MAL_OK);
    assert(storage_address == (UINT64_C(1) << 41) + 512);
    assert(MAL_Read(lun, UINT64_MAX - 512u, data, sizeof(data)) == MAL_FAIL);
    assert(MAL_Read(lun, 0, NULL, sizeof(data)) == MAL_FAIL);
}

static void process(void)
{
    callbacks++;
    if (callbacks != 1) abort();
    system_Events(); // A callback cannot recursively dispatch the registry.
    System_PowerDown();
}
DECLARE_PROCESS_SECTION(process);

static void shutdown(void)
{
    System_PowerDown(); // The shutdown sequence is already running.
}
DECLARE_POWERDOWN_SECTION(shutdown);

static const unsigned list_item = 42;
SYSTEM_SECTION_LIST(list_item, 0xF0u);

static void run_tests(void)
{
#ifdef USE_FIBER
    assert(fiber_main() != NULL && fiber_is_main(fiber_self()));
#endif
    assert(sys_heap_total() == system_heap_size && heap_size() == sys_heap_total());
    void * allocation = sys_malloc(1);
    uintptr_t address = (uintptr_t)allocation;
    uintptr_t base = (uintptr_t)system_heap;
    assert(address > base && address - base < system_heap_size);
    sys_free(allocation);

    test_heap();
    test_devices();
    test_storage();

    unsigned value = 42;
    void * entries[] = {&value};
    assert(system_Get_Item((uint32_t *)entries, (uint32_t *)(entries + 1), 0) == &value);
    assert(system_Get_Item((uint32_t *)entries, (uint32_t *)(entries + 1), UINT32_MAX) == NULL);
    assert(system_List_Get_Item(0xF0u, 0) == &list_item);
}
DECLARE_INIT_APPLICATION_SECTION(run_tests);

int main(void)
{
    assert(heap_size() == 0 && heap_in_use() == 0);
    assert(heap_malloc(1) == NULL && !irqs_masked());
    system_Startup();
    assert(callbacks == 1 && !irqs_masked());
#ifdef USE_FIBER
    assert(switch_requests > 0);
#endif
    puts("system tests passed");
    return 0;
}
