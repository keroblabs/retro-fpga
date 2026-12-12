#pragma once
#include <cstdint>

// Port-only fixture for the production VGA observer; no RTL behavior.
struct Vapple_vga_memory {
    bool clk = false;
    bool reset_n = false;
    bool vga_pixel_ce = false;
    bool vga_hsync_n = true;
    bool vga_vsync_n = true;
    bool vga_de = false;
    std::uint8_t vga_r = 0;
    std::uint8_t vga_g = 0;
    std::uint8_t vga_b = 0;
};
