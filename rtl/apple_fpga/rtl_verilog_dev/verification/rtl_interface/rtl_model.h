#ifndef model_apple_vga_memory_internal_hpp
#define model_apple_vga_memory_internal_hpp

////////////////////////////////////////////////////////////////////////////////////

#include "types.h"
#include "Vapple_vga_memory.h"

#ifdef __cplusplus
extern "C" {
#endif

////////////////////////////////////////////////////////////////////////////////////

#define BLOCK_NAME      "apple_vga_memory"

////////////////////////////////////////////////////////////////////////////////////

typedef Vapple_vga_memory  model_test_t;

typedef uint32_t (*iterate_hdl_t)(void * p_rtl);

typedef struct model_data_t_
{
    model_test_t *p_model;

    uint32_t clock_counter;
    bool_t print_enabled;

} rtl_data_t;

typedef struct cpu_bus_t_
{
    uint32_t    addr;
    uint8_t     data;
    bool_t      rw;
    bool_t      m1;

} cpu_bus_t;

////////////////////////////////////////////////////////////////////////////////////

void rtl_destroy(void * p_rtl);

void rtl_reset(void * p_rtl);

uint32_t rtl_iterate(void * p_rtl);

void rtl_iterate_clocks(void * p_rtl, uint32_t clocks);

void * rtl_init(bool_t print_enabled);

////////////////////////////////////////////////////////////////////////////////////

#ifdef __cplusplus
}
#endif

#endif /* model_apple_vga_memory_internal_hpp */
