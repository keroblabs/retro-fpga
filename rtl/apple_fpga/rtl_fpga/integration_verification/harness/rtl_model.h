#pragma once

// Minimal adapter for the existing standalone SDRAM and VGA pin models.
// The generated top changes; the external pin names and model algorithms
// remain the same. No dependency on the old CPU queue or model scheduler.
#include "types.h"
#ifdef INTEGRATION_HARDWARE_CPU_TOP
#include "Vapple_fpga_cpu_top.h"
using model_test_t = Vapple_fpga_cpu_top;
#else
#include "Vapple_fpga_core.h"
using model_test_t = Vapple_fpga_core;
#endif

struct rtl_data_t {
    model_test_t* p_model;
    uint32_t clock_counter;
    bool_t print_enabled;
};
