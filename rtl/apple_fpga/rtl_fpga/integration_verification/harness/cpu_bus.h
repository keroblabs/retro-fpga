#pragma once

// Minimal compile-time interface required by the canonical Phase 6B
// SpiController. No CPU model, memory model or phase generation here.
#include "rtl_model.h"
#include <functional>
#include <cstdint>

struct Driver {
    model_test_t& rtl;
    std::function<void()> before_tick;
    std::function<void(uint16_t)> advance;
    void read(uint16_t address) { advance(address); }
};
