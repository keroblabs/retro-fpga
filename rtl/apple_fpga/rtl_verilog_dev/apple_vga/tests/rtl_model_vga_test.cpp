#include "rtl_model_vga.h"
#include <cassert>
#include <initializer_list>

static unsigned callbacks;
static bool constant_image;

static uint16_t pixel(unsigned x, unsigned y)
{
    return constant_image ? 0 : uint16_t(((x & 15) << 8) | ((y & 15) << 4) | ((x + y) & 15));
}

static void retrace(void *, uint16_t *buffer)
{
    for (unsigned x = 0; x < 640; ++x)
        for (unsigned y = 0; y < 480; ++y)
            assert(buffer[y * 640 + x] == pixel(x, y));
    ++callbacks;
}

// Hold each pixel for the supplied number of master clocks. Call the
// observer on both clock edges to catch duplicate/misphased sampling.
static void sample(rtl_data_t &rtl, unsigned x, unsigned y, unsigned clocks)
{
    auto &model = *rtl.p_model;
    model.vga_hsync_n = !(x >= 656 && x < 752);
    model.vga_vsync_n = !(y >= 490 && y < 492);
    model.vga_de = x < 640 && y < 480;
    const auto rgb = pixel(x, y);
    model.vga_r = (rgb >> 8) & 15;
    model.vga_g = (rgb >> 4) & 15;
    model.vga_b = rgb & 15;
    for (unsigned cycle = 0; cycle < clocks; ++cycle)
    {
        model.vga_pixel_ce = cycle == 0;
        model.clk = true;
        rtl_vga_bus_process(&rtl);
        model.clk = false;
        rtl_vga_bus_process(&rtl);
    }
}

static void frame(rtl_data_t &rtl, unsigned clocks)
{
    for (unsigned y = 0; y < 525; ++y)
        for (unsigned x = 0; x < 800; ++x)
            sample(rtl, x, y, clocks);
}

int main()
{
    for (unsigned clocks : {2u, 4u})
    {
        for (bool constant : {false, true})
        {
            Vapple_vga_memory model;
            rtl_data_t rtl{};
            rtl.p_model = &model;
            callbacks = 0;
            constant_image = constant;
            rtl_vga_bus_init(&rtl, 0);
            rtl_vga_bus_set_retrace_callback(retrace);
            rtl_vga_bus_process(&rtl);
            model.reset_n = true;
            // Begin during active video; discard this initial partial frame.
            for (unsigned y = 250; y < 525; ++y)
                for (unsigned x = 0; x < 800; ++x)
                    sample(rtl, x, y, clocks);
            assert(callbacks == 0);
            frame(rtl, clocks);
            assert(callbacks == 1);
            frame(rtl, clocks);
            assert(callbacks == 2);
            // Reset during capture, then resume at an arbitrary raster phase.
            for (unsigned x = 0; x < 320; ++x) sample(rtl, x, 0, clocks);
            model.reset_n = false;
            rtl_vga_bus_process(&rtl);
            model.reset_n = true;
            frame(rtl, clocks);
            assert(callbacks == 2);
            frame(rtl, clocks);
            assert(callbacks == 3);
            rtl_vga_bus_destroy();
        }
    }
    puts("PASS C++ VGA observer: public pixel enable at both master rates, all 640x480 RGB444 pixels including line starts/ends, constant black, no duplicate falling-edge samples, partial-frame rejection and reset recovery");
}
