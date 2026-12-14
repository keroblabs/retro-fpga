#include "rtl_model_sdram.h"
#include "rtl_model_vga.h"
#include "verilated.h"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

constexpr unsigned CLOCK_HZ = INTEGRATION_CLOCK_HZ;
constexpr unsigned PERIOD = CLOCK_HZ == 100700000 ? 96 : 48;
constexpr unsigned HALF = PERIOD / 2;
constexpr unsigned FRAME_CLOCKS = 800 * 525 * (CLOCK_HZ / 25175000);
constexpr unsigned REFRESH_LIMIT = uint64_t(CLOCK_HZ) * INTEGRATION_REFI_NS / 1000000000;

// Passive raster observer; counts complete frames rather than accepting
// a partial power-up frame as evidence of valid timing.
struct Raster {
    bool previous_vsync = true;
    bool synced = false;
    unsigned total = 0, active = 0, hlow = 0, vlow = 0, frames = 0;

    void sample(const model_test_t& p) {
        if (!p.vga_pixel_ce)
            return;
        if (p.vga_vsync_n && !previous_vsync) {
            if (synced) {
                if (total != 800 * 525 || active != 640 * 480 ||
                    hlow != 96 * 525 || vlow != 2 * 800)
                    throw std::runtime_error("incorrect complete VGA raster");
                ++frames;
            }
            synced = true;
            total = active = hlow = vlow = 0;
        }
        previous_vsync = p.vga_vsync_n;
        if (synced) {
            ++total;
            active += p.vga_de != 0;
            hlow += p.vga_hsync_n == 0;
            vlow += p.vga_vsync_n == 0;
        }
    }
};

// Observe real SDRAM command pins using the same sampling edge as the
// functional pin model. No DEBUG_refresh or internal cache state used.
struct MemoryMonitor {
    bool tracking = false;
    unsigned refreshes = 0, reads = 0, writes = 0;
    unsigned last = 0, max_gap = 0, cas = 0;

    void sample(const model_test_t& p, unsigned edge) {
        const unsigned cmd = (p.SD_ras << 2) | (p.SD_cas << 1) | p.SD_we;
        const bool selected = p.SD_cke && !p.SD_cs;
        if (selected && cmd == 0)
            cas = (p.SD_addr >> 4) & 7;
        if (!p.SD_ready) {
            tracking = false;
            return;
        }
        if (!tracking) {
            tracking = true;
            last = edge;
        }
        if (selected && cmd == 1) {
            ++refreshes;
            max_gap = std::max(max_gap, edge - last);
            last = edge;
        }
        if (selected && cmd == 4) ++writes;
        if (selected && cmd == 5) ++reads;
        if (edge - last > REFRESH_LIMIT)
            throw std::runtime_error("SDRAM refresh deadline missed");
    }
};

struct Harness {
    model_test_t p;
    rtl_data_t pins{&p, 0, FALSE};
    Raster raster;
    MemoryMonitor memory;
    unsigned rises = 0, falls = 0, ready_rises = 0, completions = 0;
    unsigned last_rise = 0, last_fall = 0;
    bool ready_seen = false;

    Harness() {
        p.clk = 0;
        p.reset_n = 0;
        p.core_addr = 0xc0f0; // neutral, unclaimed local read
        p.core_rw = 1;
        p.core_m1 = 0;
        p.core_wdata = 0;
        p.core_halted = 0;
        p.spi_cs = 1;
        p.spi_clk = 0;
        p.spi_mosi = 0;
        p.CAS_IN = 0;
        p.SD_data = 0;
        p.eval();
        rtl_sdram_bus_init(&pins, 0x1000000);
        rtl_vga_bus_init(&pins, 0);
    }

    ~Harness() {
        rtl_vga_bus_destroy();
        rtl_sdram_bus_destroy();
        p.final();
    }

    void check(bool condition, const char* message) const {
        if (!condition)
            throw std::runtime_error(std::string(message) +
                " [master edge=" + std::to_string(pins.clock_counter) +
                ", cpu_clk=" + std::to_string(p.cpu_clk) +
                ", cpu_ready=" + std::to_string(p.cpu_ready) +
                ", SD_ready=" + std::to_string(p.SD_ready) + "]");
    }

    // One master edge. Consume pre-edge enables and external SDRAM
    // commands, then evaluate the actual RTL posedge and settled pins.
    // The harness never assigns cpu_clk, phase enables, ready or done.
    void tick() {
        const bool rise = p.cpu_rise_ce;
        const bool fall = p.cpu_fall_ce;
        const bool ready = p.cpu_ready;
        const bool old_clk = p.cpu_clk;
        const unsigned edge = pins.clock_counter;

        if (p.reset_n) {
            check(!(rise && fall), "simultaneous phase enables");
            check(!ready || p.SD_ready, "CPU ready before SDRAM ready");
            if (rise) {
                if (rises) check(edge - last_rise == PERIOD, "CPU rise period");
                if (falls) check(edge - last_fall == HALF, "CPU low width");
                last_rise = edge;
                ++rises;
                if (ready) ++ready_rises;
            }
            if (fall) {
                if (falls) check(edge - last_fall == PERIOD, "CPU fall period");
                if (rises) check(edge - last_rise == HALF, "CPU high width");
                last_fall = edge;
                ++falls;
            }
            memory.sample(p, edge);
            raster.sample(p);
            rtl_vga_bus_process(&pins);
        }

        rtl_sdram_bus_process(&pins);
        p.clk = 1;
        p.eval();
        p.clk = 0;
        p.eval();
        ++pins.clock_counter;

        if (p.reset_n) {
            check(bool(p.cpu_clk) == (rise ? true : fall ? false : old_clk),
                  "registered CPU phase disagrees with enable");
            check(!p.phase_overrun && !p.fetch_error && !p.video_underrun,
                  "sticky RTL timing/video error");
            if (p.cpu_ready && !ready_seen) {
                check(rise && p.SD_ready, "ready handoff not on physical rise");
                ready_seen = true;
            }
            if (!ready_rises)
                check(!p.core_done && !p.core_rdata_valid,
                      "CPU response before first ready-qualified rise");

            // Neutral local read completes exactly on each real ready
            // rise; a deselected bridge completion must not leak through.
            check(bool(p.core_done) == (ready && rise),
                  "neutral local cycle completion timing");
            if (p.core_done) {
                check(p.core_rdata_valid && p.core_rdata == 0,
                      "neutral local read result");
                ++completions;
            }
            check(!p.core_halt_request, "unexpected halt request");
            check(!p.SPK_OUT && !p.CAS_OUT, "unexpected I/O side effect");
        }
    }

    void reset() {
        for (unsigned i = 0; i < 40; ++i) tick();
        check(!p.cpu_ready && !p.core_done && !p.core_rdata_valid,
              "reset left CPU interface active");
        p.reset_n = 1;
        p.eval();
    }

    void wiring_reset() {
        reset();
        const unsigned init_limit = CLOCK_HZ / 100; // 10 ms simulated
        while (!p.cpu_ready && pins.clock_counter < init_limit)
            tick();
        check(p.cpu_ready && p.SD_ready && ready_seen, "SDRAM initialization timeout");

        const unsigned deadline = pins.clock_counter + 3 * FRAME_CLOCKS;
        while (!raster.frames && pins.clock_counter < deadline)
            tick();

        check(raster.frames >= 1, "no complete VGA raster");
        check(ready_rises > 100 && completions == ready_rises,
              "missing CPU cycles after startup");
        check(memory.cas == INTEGRATION_CAS_LATENCY, "SDRAM CAS mode mismatch");
        check(memory.refreshes > 0 && memory.reads > 0,
              "no real refresh/video memory activity");
        check(memory.writes == 0, "unsolicited physical SDRAM write");

        std::cout << "PASS integration wiring_reset " << CLOCK_HZ
                  << " Hz, CAS " << memory.cas
                  << ", CPU cycles=" << completions
                  << ", frames=" << raster.frames
                  << ", SDRAM reads=" << memory.reads
                  << ", refreshes=" << memory.refreshes
                  << ", max refresh gap=" << memory.max_gap
                  << "/" << REFRESH_LIMIT << " clocks\n";
    }
};

} // namespace

int main(int argc, char** argv) {
    Verilated::commandArgs(argc, argv);
    Verilated::threadContextp()->threads(1);
    if (argc != 2 || std::string(argv[1]) != "wiring_reset") {
        std::cerr << "usage: integration_tests wiring_reset\n";
        return 2;
    }
    try {
        Harness harness;
        harness.wiring_reset();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL integration wiring_reset: " << e.what() << "\n";
        return 1;
    }
}
