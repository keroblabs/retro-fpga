#include <cassert>
#include <cstdio>
#include "rtl_sdram.h"

static loop_hdl_t memory_tick = nullptr;
static void *memory_context = nullptr;
extern "C" void rtl_model_hook_loop(model_data_t *, loop_hdl_t callback, void *context)
{
    memory_tick = callback;
    memory_context = context;
}

static void await_completion(Vapple2_top &ports)
{
    for (unsigned n = 0; n < 32 && !ports.mem_done; ++n)
        memory_tick(memory_context);
    assert(ports.mem_done);
    memory_tick(memory_context); // DONE -> IDLE, clears completion
    assert(!ports.mem_done);
}

int main()
{
    Vapple2_top ports;
    model_data_t model{};
    model.model = &ports;
    auto *context = rtl_sdram_init(&model, 16);
    assert(context && memory_tick);
    std::uint32_t expected = 0;
    for (unsigned value = 0; value < 256; ++value) {
        for (unsigned lane = 0; lane < 4; ++lane) {
            ports.mem_addr = lane;
            ports.mem_wdata = static_cast<std::uint8_t>(value);
            ports.mem_wr = true;
            memory_tick(memory_context); // capture the pulse and byte
            ports.mem_wr = false;
            ports.mem_addr = 12;
            ports.mem_wdata = static_cast<std::uint8_t>(value ^ 0xff);
            await_completion(ports);
            const unsigned shift = lane * 8;
            expected = (expected & ~(0xffu << shift)) | (value << shift);
            assert(context->memory_ram[0] == expected);
            assert(context->memory_ram[3] == 0);
            ports.mem_addr = lane;
            ports.mem_rd = true;
            memory_tick(memory_context);
            ports.mem_rd = false;
            ports.mem_addr = 12;
            await_completion(ports);
            assert(ports.mem_rdata == expected);
        }
    }
    rtl_sdram_cleanup(context);
    std::puts("PASS C++ SDRAM model: 1024 byte writes, all lanes/values, captured payload, aligned reads");
}
