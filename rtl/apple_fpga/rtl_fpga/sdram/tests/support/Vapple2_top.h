#pragma once
#include <cstdint>
// Port-only fixture for the real rtl_interface/rtl_sdram.cpp unit test.
// No RTL or memory-model behavior is implemented here.
struct Vapple2_top {
    std::uint32_t mem_addr = 0;
    std::uint32_t mem_rdata = 0;
    std::uint8_t mem_wdata = 0;
    bool mem_rd = false;
    bool mem_wr = false;
    bool mem_done = false;
};
