#ifndef model_apple_vga_memory_sdram_internal_hpp
#define model_apple_vga_memory_sdram_internal_hpp

////////////////////////////////////////////////////////////////////////////////////

#include "rtl_model.h"

#ifdef __cplusplus
extern "C" {
#endif

////////////////////////////////////////////////////////////////////////////////////

void rtl_sdram_bus_process(void * p_data);

void rtl_sdram_bus_init(rtl_data_t * rtl_data, uint32_t create_size);

void rtl_sdram_bus_destroy(void);

////////////////////////////////////////////////////////////////////////////////////

#ifdef __cplusplus
}
#endif

#endif /* model_apple_vga_memory_sdram_internal_hpp */
