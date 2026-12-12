#include "rtl_model_cpu.h"
#include "rtl_model_vga.h"
#include "pipe.h"
#include <cassert>
#include <initializer_list>

static unsigned writes;
static unsigned frames;
static uint8_t character_rom[4096];

static void tick(rtl_data_t *rtl)
{
    rtl_iterate(rtl);
    const auto &p = *rtl->p_model;
    assert(!p.phase_overrun && !p.fetch_error);
    if (!p.SD_cs && p.SD_ras && !p.SD_cas && !p.SD_we) {
        assert(p.cpu_ready);
        ++writes;
    }
}

static cpu_bus_t response(rtl_data_t *rtl)
{
    unsigned cycles = 0;
    while (!cpu_bus_request_done(rtl) && cycles++ < 200000) tick(rtl);
    if (!cpu_bus_request_done(rtl)) {
        fprintf(stderr, "FAIL: queued CPU request did not complete (cpu_ready=%u)\n",
                unsigned(rtl->p_model->cpu_ready));
        abort();
    }
    auto *pending = cpu_bus_response(rtl);
    assert(pending);
    const auto result = *pending;
    pipe_release_buffer(reinterpret_cast<uint8_t *>(pending));
    return result;
}

static cpu_bus_t transfer(rtl_data_t *rtl, uint32_t address, uint8_t value,
                          bool read, bool instruction = false)
{
    cpu_bus_t request{address, value, bool_t(read), bool_t(instruction)};
    cpu_bus_request(rtl, &request);
    const auto result = response(rtl);
    assert(result.addr == address && result.rw == read && result.m1 == instruction);
    if (!read) assert(result.data == value);
    return result;
}

static void retrace(void *, uint16_t *pixels)
{
    if (++frames < 2) return; // Allow the first prefetched line to be replaced.
    for (unsigned row = 0; row < 8; ++row) {
        for (unsigned column = 0; column < 2; ++column) {
            const unsigned code = column ? 0xb4 : 0xb2;
            const auto glyph = character_rom[0x400 + (code & 0x3f) * 8 + row];
            for (unsigned bit = 0; bit < 7; ++bit) {
                const uint16_t expected = (glyph & (1u << bit)) ? 0xf79e : 0;
                const unsigned x = 2 * (40 + column * 14 + bit * 2);
                const unsigned y = 2 * (48 + row * 2);
                for (unsigned dy = 0; dy < 4; ++dy)
                    for (unsigned dx = 0; dx < 4; ++dx)
                        assert(pixels[(y + dy) * SDL_SCREEN_WIDTH + x + dx] == expected);
            }
        }
    }
}

int main()
{
    auto *rom = fopen("verilog/apple_vga/charmap.hex", "r");
    assert(rom);
    for (auto &byte : character_rom) {
        unsigned value;
        assert(fscanf(rom, "%x", &value) == 1);
        byte = uint8_t(value);
    }
    fclose(rom);
    auto *rtl = static_cast<rtl_data_t *>(rtl_init(FALSE));
    assert(rtl);
    rtl_reset(rtl);
    assert(!rtl->p_model->cpu_ready);

    // Same stack-based startup write as main(); the queued request owns a copy.
    cpu_bus_t startup{0x400, 0xb2, FALSE, FALSE};
    cpu_bus_request(rtl, &startup);
    startup = {0x401, 0xff, TRUE, TRUE};
    auto result = response(rtl);
    assert(result.addr == 0x400 && result.data == 0xb2 && !result.rw && !result.m1);
    assert(writes == 1);
    assert(transfer(rtl, 0x400, 0, true).data == 0xb2);
    assert(transfer(rtl, 0x400, 0, true, true).data == 0xb2);

    // Reuse one caller-owned object for queued MAIN/AUX writes, all byte lanes.
    const uint32_t addresses[] = {0x10400, 0x401, 0x10401};
    const uint8_t values[] = {0xa3, 0xb4, 0xa5};
    cpu_bus_t queued{};
    for (unsigned n = 0; n < 3; ++n) {
        queued = {addresses[n], values[n], FALSE, FALSE};
        cpu_bus_request(rtl, &queued);
    }
    for (unsigned n = 0; n < 3; ++n) {
        result = response(rtl);
        assert(result.addr == addresses[n] && result.data == values[n] && !result.rw);
    }
    for (unsigned n = 0; n < 3; ++n)
        assert(transfer(rtl, addresses[n], 0, true).data == values[n]);
    assert(transfer(rtl, 0x400, 0, true, true).data == 0xb2);

    // Separate 1 MiB regions and all four SDRAM banks must retain distinct bytes.
    for (unsigned region : {1u, 4u, 8u, 12u})
        transfer(rtl, (region << 20) | 0x400, uint8_t(0xb0 + region), false);
    for (unsigned region : {1u, 4u, 8u, 12u})
        assert(transfer(rtl, (region << 20) | 0x400, 0, true).data == 0xb0 + region);
    assert(transfer(rtl, 0x400, 0, true).data == 0xb2);
    assert(writes == 8);
    for (unsigned n = 0; n < 1000; ++n) tick(rtl);
    assert(writes == 8 && !cpu_bus_request_done(rtl)); // No repeated stale writes.

    rtl_vga_bus_set_retrace_callback(retrace);
    unsigned cycles = 0;
    while (frames < 2 && cycles++ < 4000000) tick(rtl);
    assert(frames >= 2 && !rtl->p_model->video_underrun);

    // Reset cancels an unread response, an armed write and a queued request.
    cpu_bus_t cancelled{0x400, 0, TRUE, FALSE};
    cpu_bus_request(rtl, &cancelled);
    cycles = 0;
    while (!cpu_bus_request_done(rtl) && cycles++ < 1000) tick(rtl);
    assert(cpu_bus_request_done(rtl));
    cancelled = {0x402, 0xba, FALSE, FALSE};
    cpu_bus_request(rtl, &cancelled);
    cycles = 0;
    while (rtl->p_model->cpu_rw && cycles++ < 1000) tick(rtl);
    assert(!rtl->p_model->cpu_rw && !rtl->p_model->cpu_clk);
    cpu_bus_request(rtl, &cancelled);
    rtl_reset(rtl);
    assert(!cpu_bus_request_done(rtl) && rtl->p_model->cpu_rw);
    assert(transfer(rtl, 0x400, 0, true).data == 0xb2); // RAM survives reset.
    assert(transfer(rtl, 0x402, 0, true).data == 0); // Cancelled write did not commit.
    transfer(rtl, 0x402, 0xbb, false);
    assert(transfer(rtl, 0x402, 0, true, true).data == 0xbb);
    assert(writes == 9 && !cpu_bus_request_done(rtl));
    rtl_destroy(rtl);
    printf("PASS CPU bus %u Hz CAS %u: startup/queued writes, MAIN/AUX lanes, cache reads, all SDRAM banks, exactly-once completion, visible text glyphs and reset recovery\n",
           TEST_CLOCK_HZ, TEST_CL);
}
