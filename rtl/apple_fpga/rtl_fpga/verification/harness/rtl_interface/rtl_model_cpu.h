#ifndef model_apple_vga_memory_cpu_internal_hpp
#define model_apple_vga_memory_cpu_internal_hpp

////////////////////////////////////////////////////////////////////////////////////

#include "rtl_model.h"

#ifdef __cplusplus
extern "C" {
#endif

////////////////////////////////////////////////////////////////////////////////////

void cpu_bus_process(void * p_data);

void cpu_bus_init(rtl_data_t * rtl_data);

// Cancel pending/queued work and return the CPU inputs to a benign read.
void cpu_bus_reset(rtl_data_t * rtl_data);

// Enqueues a copy; the caller retains ownership of bus_req.
void cpu_bus_request(rtl_data_t * rtl_data, cpu_bus_t * bus_req);

bool_t cpu_bus_request_done(rtl_data_t * rtl_data);

// Returns an owned response; release it with pipe_release_buffer() after use.
cpu_bus_t * cpu_bus_response(rtl_data_t * rtl_data);

void cpu_bus_destroy(rtl_data_t * rtl_data);

////////////////////////////////////////////////////////////////////////////////////

#ifdef __cplusplus
}
#endif

#endif /* model_apple_vga_memory_cpu_internal_hpp */
