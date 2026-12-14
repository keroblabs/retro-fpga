#include "rtl_model_sdram.h"
#include "rtl_model_vga.h"
#include "verilated.h"
#include "mmu_reference.h"
#include "iou_reference.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <optional>
#include <vector>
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

    // Independent pin observer, not a second SDRAM model. Reconstruct
    // physical addresses from ACTIVE and column commands to score CPU
    // writes and distinguish high-phase cache fills from video reads.
    struct Write {
        uint32_t address;
        uint8_t data;
    };
    std::array<unsigned,4> row{};
    std::vector<Write> byte_writes;
    std::vector<uint32_t> cpu_reads;
    unsigned write_commands = 0;

    void clear_transaction() {
        byte_writes.clear();
        cpu_reads.clear();
        write_commands = 0;
    }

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
        if (selected && cmd == 3)
            row[p.SD_ba] = p.SD_addr & 0x7ff;
        if (selected && (cmd == 4 || cmd == 5)) {
            const uint32_t word = ((uint32_t(p.SD_ba) << 20) |
                                   (uint32_t(row[p.SD_ba]) << 9) |
                                   (p.SD_addr & 0x1ff)) * 4;
            if (cmd == 4) {
                ++writes;
                ++write_commands;
                for (unsigned lane = 0; lane < 4; ++lane) {
                    if (!(p.SD_dqm & (1u << lane)))
                        byte_writes.push_back({word + lane,
                            uint8_t(p.SD_data__out >> (lane * 8))});
                }
            } else {
                ++reads;
                if (p.cpu_clk)
                    cpu_reads.push_back(word);
            }
        }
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
    bool neutral_smoke = true;
    MmuReference mmu;
    IouReference iou;
    std::array<uint8_t,256> boot_rom{};
    // The canonical SDRAM model starts all bytes at A0. Expectations are
    // independent logical bytes, never read from or written into that model.
    std::vector<uint8_t> expected = std::vector<uint8_t>(0x110000, 0xa0);
    unsigned transactions = 0, latest_completion = 0;
    unsigned last_cpu_reads = 0;
    unsigned last_retired_edge = 0;
    uint16_t last_retired_address = 0;
    bool last_retired_read = true;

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
                ", SD_ready=" + std::to_string(p.SD_ready) +
                ", CPU address=" + std::to_string(p.core_addr) +
                ", read=" + std::to_string(p.core_rw) + "]");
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
            if (p.phase_overrun || p.fetch_error || p.video_underrun) {
                std::cerr << "RTL error flags: phase_overrun=" << unsigned(p.phase_overrun)
                          << " fetch_error=" << unsigned(p.fetch_error)
                          << " video_underrun=" << unsigned(p.video_underrun)
                          << " v_blanking=" << unsigned(p.v_blanking)
                          << " physical_fall=" << fall << "\n"
                          << "Last retired CPU operation: edge=" << last_retired_edge
                          << " address=$" << std::hex << last_retired_address
                          << std::dec << " read=" << last_retired_read << "\n"
                          << "Oracle video controls before current edge: TEXT=" << iou.text
                          << " MIXED=" << iou.mixed << " HIRES=" << mmu.hires
                          << " PAGE2=" << mmu.page2 << " 80COL=" << iou.col80
                          << " ALTCHAR=" << iou.altchar << "\n";
                check(false, "sticky RTL timing/video error");
            }
            if (p.cpu_ready && !ready_seen) {
                check(rise && p.SD_ready, "ready handoff not on physical rise");
                ready_seen = true;
            }
            if (!ready_rises)
                check(!p.core_done && !p.core_rdata_valid,
                      "CPU response before first ready-qualified rise");

            // Neutral local read completes exactly on each real ready
            // rise; a deselected bridge completion must not leak through.
            if (neutral_smoke) {
                check(bool(p.core_done) == (ready && rise),
                      "neutral local cycle completion timing");
                if (p.core_done) {
                    check(p.core_rdata_valid && p.core_rdata == 0,
                          "neutral local read result");
                    ++completions;
                }
                check(!p.SPK_OUT && !p.CAS_OUT, "unexpected I/O side effect");
            }
            check(!p.core_halt_request, "unexpected halt request");
        }
    }

    void reset() {
        for (unsigned i = 0; i < 40; ++i) tick();
        check(!p.cpu_ready && !p.core_done && !p.core_rdata_valid,
              "reset left CPU interface active");
        p.reset_n = 1;
        p.eval();
    }

    void start() {
        reset();
        const unsigned init_limit = CLOCK_HZ / 100; // 10 ms simulated
        while (!p.cpu_ready && pins.clock_counter < init_limit)
            tick();
        check(p.cpu_ready && p.SD_ready && ready_seen, "SDRAM initialization timeout");
    }

    void wiring_reset() {
        start();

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

    // MAIN occupies odd physical bytes, AUX0 even; remaining banks
    // are linear. This arithmetic mapping is assertion-only.
    static uint32_t physical(uint32_t logical) {
        if (logical < 0x10000) return 2 * logical + 1;
        if (logical < 0x20000) return 2 * (logical - 0x10000);
        return logical;
    }

    void check_io(const IouReference& ref) {
        check(bool(p.SPK_OUT) == ref.speaker, "speaker side effect");
        check(bool(p.CAS_OUT) == ref.cassette, "cassette side effect");
        check(bool(p.AN0) == ref.annunciator[0] &&
              bool(p.AN1) == ref.annunciator[1] &&
              bool(p.AN2) == ref.annunciator[2] &&
              bool(p.AN3) == ref.annunciator[3], "annunciator side effect");
    }

    void begin_transactions() {
        std::ifstream f(INTEGRATION_BOOT_ROM);
        unsigned b;
        for (auto& byte : boot_rom) {
            check(bool(f >> std::hex >> b) && b <= 255, "invalid boot ROM fixture");
            byte = uint8_t(b);
        }
        check(!(f >> b), "extra boot ROM bytes");
        start();
        // Ready arrives on an initial physical rise. The first complete
        // CPU transaction is at the following rise, not its partial fall.
        // Keep the neutral request in place until that low phase.
        while (p.cpu_clk) tick();
        check(!p.core_done && !p.core_rdata_valid,
              "partial startup fall produced a response");
        neutral_smoke = false;
    }

    // Full CPU transaction, paced solely by the exposed physical phase
    // enables. Start in low phase, set pins before rise, hold through fall.
    // The reference predicts expected values but never drives responses.
    uint8_t access(Request req, std::optional<unsigned> expected_reads = {}) {
        check(p.cpu_ready && !p.cpu_clk, "CPU request must start in ready low phase");
        const Mapping mapping = mmu.predict(req, boot_rom);
        auto wanted = mapping.local_data;
        if (req.read && mapping.owner == Owner::Memory)
            wanted = expected.at(mapping.address);

        p.core_addr = req.address;
        p.core_rw = req.read;
        p.core_m1 = req.instruction;
        p.core_wdata = req.data;
        p.eval();

        // Finish the actual low phase (video fetch may still be active).
        const unsigned previous_writes = memory.writes;
        unsigned guard = 0;
        while (!p.cpu_rise_ce) {
            check(++guard <= PERIOD, "timeout waiting for physical rise");
            tick();
            check(!p.core_done, "orphan CPU completion in low phase");
            check(memory.writes == previous_writes, "unexpected low-phase SDRAM write");
        }

        // C019 is sampled at the actual rise, not when the host staged
        // the request, because blanking may change during the low phase.
        if (mapping.owner == Owner::Local) {
            auto value = iou.read_value(req, p.v_blanking, p.CAS_IN);
            if (value) wanted = value;
        }
        memory.clear_transaction();
        const unsigned rise_edge = pins.clock_counter;
        unsigned count = 0, latency = 0;
        uint8_t value = 0;

        // Capture post-edge local, PROM or memory response. It must be
        // available before the falling enable is consumed, not afterward.
        do {
            tick();
            const unsigned offset = pins.clock_counter - rise_edge - 1;
            check(offset < HALF, "CPU high phase timeout");
            check(p.cpu_clk, "unexpected early CPU fall");
            if (p.core_done) {
                check(++count == 1, "duplicate CPU completion");
                latency = offset;
                value = p.core_rdata;
                check(bool(p.core_rdata_valid) == req.read, "response validity");
                if (req.read && wanted)
                    check(value == *wanted, "CPU read data mismatch");
            }
            check(bool(p.core_rdata_valid) == (req.read && count != 0),
                  "CPU read-valid outside completed read");
            if (req.read && count)
                check(p.core_rdata == value, "CPU read data changed before fall");
            check_io(iou);
        } while (!p.cpu_fall_ce);

        check(count == 1, "CPU response missed physical fall");
        if (mapping.owner == Owner::Local)
            check(latency == 0, "local completion not on rise");
        else if (mapping.owner == Owner::Boot)
            check(latency == 1, "PROM completion not on next master edge");
        else
            check(latency > 0, "memory completed on CPU capture edge");

        // The actual falling edge commits Apple soft-switch side effects.
        tick();
        check(!p.cpu_clk && !p.core_done, "completion on physical fall");
        check(bool(p.core_rdata_valid) == req.read, "read-valid lost at fall");
        if (req.read) check(p.core_rdata == value, "read data lost at fall");
        mmu.commit(req);
        iou.commit(req);
        last_retired_edge = pins.clock_counter - 1;
        last_retired_address = req.address;
        last_retired_read = req.read;
        check_io(iou);

        if (mapping.owner == Owner::Memory && !req.read) {
            check(memory.write_commands == 1 && memory.byte_writes.size() == 1,
                  "missing or duplicate physical byte write");
            const auto& w = memory.byte_writes.front();
            check(w.address == physical(mapping.address), "physical write address mismatch");
            check(w.data == req.data, "physical write data mismatch");
            expected.at(mapping.address) = req.data;
        } else {
            check(memory.write_commands == 0 && memory.byte_writes.empty(),
                  "unsolicited physical SDRAM write");
        }

        if (mapping.owner != Owner::Memory || !req.read)
            check(memory.cpu_reads.empty(), "unexpected CPU-slot physical read");
        else {
            check(memory.cpu_reads.size() <= 1, "duplicate CPU cache fill");
            for (auto addr : memory.cpu_reads)
                check(addr == (physical(mapping.address) & ~uint32_t(3)),
                      "physical cache-fill address mismatch");
        }
        if (expected_reads)
            check(memory.cpu_reads.size() == *expected_reads,
                  "unexpected cache hit/miss physical read count");

        last_cpu_reads = unsigned(memory.cpu_reads.size());
        latest_completion = std::max(latest_completion, latency);
        ++transactions;
        return value;
    }

    uint8_t rd(uint16_t address, bool instruction = false,
               std::optional<unsigned> expected_reads = {}) {
        return access({address,true,0,instruction}, expected_reads);
    }

    void wr(uint16_t address, uint8_t data = 0) {
        access({address,false,data,false});
    }

    void startup_prom() {
        begin_transactions();
        // Every byte of the synthesized PROM, including reset vector.
        for (unsigned address = 0xff00; address <= 0xffff; ++address)
            rd(uint16_t(address), true, 0);
        check(rd(0xfffc,true,0) == 0 && rd(0xfffd,true,0) == 0xff,
              "reset vector is not FF00");
        // C046 read must not disable overlay; writing it must hand off
        // to actual SDRAM-backed ROM, not a host-preloaded ROM image.
        rd(0xc046);
        rd(0xff00,true,0);
        wr(0xc046);
        rd(0xff00,true,1);
        rd(0xff00,true,0);
    }

    void local_io() {
        begin_transactions();
        rd(0xc0f0);
        rd(0xc030); wr(0xc03f);
        rd(0xc020); wr(0xc02f);
        for (unsigned address = 0xc050; address <= 0xc05f; ++address)
            rd(uint16_t(address));
        for (unsigned address = 0xc000; address <= 0xc00f; ++address)
            wr(uint16_t(address));
        for (unsigned address = 0xc011; address <= 0xc01f; ++address)
            rd(uint16_t(address));
        rd(0xc07f);
        p.CAS_IN = 1;
        rd(0xc060);
        p.CAS_IN = 0;
        rd(0xc068);

        // Local accesses must coexist with a real complete VGA raster.
        // Continue ordinary CPU local reads; do not stop physical time.
        const unsigned deadline = pins.clock_counter + 3 * FRAME_CLOCKS;
        while (!raster.frames && pins.clock_counter < deadline)
            rd(0xc019);
        check(raster.frames > 0, "no complete raster during CPU I/O");
        check(memory.writes == 0, "local I/O wrote SDRAM");
    }

    void memory_bus() {
        begin_transactions();
        // Cold fill then hot read on a non-video address. MAIN is
        // interleaved, so consecutive logical bytes need not share a word.
        rd(0x1200,false,1);
        rd(0x1200,false,0);
        rd(0x1201,false,0);
        wr(0x1200,0x35);
        rd(0x1200,false,1);
        rd(0x1200,false,0);
        rd(0x1201,false,0);

        // Exercise all four physical byte lanes via MAIN and AUX0,
        // preserve neighbours, and prove data/instruction coherence.
        for (unsigned aux : {0u,1u}) {
            wr(aux ? 0xc003 : 0xc002);
            wr(aux ? 0xc005 : 0xc004);
            for (unsigned i = 0; i < 8; ++i)
                wr(uint16_t(0x1800+i),uint8_t(0x40+aux*16+i));
            for (unsigned i = 0; i < 8; ++i)
                rd(uint16_t(0x1800+i));
            rd(0x1800,true,1);
            rd(0x1800,true,0);
            wr(0x1800,0xea);
            rd(0x1800,true,1);
            rd(0x1800,true,0);
            rd(0x1800,false,1);
            rd(0x1801,false,0);
        }
        wr(0xc002); wr(0xc004);
        rd(0x1800);
        rd(0x1801);
        // Physical 1 KiB cache-index conflict (512 logical MAIN bytes).
        rd(0x2200,false,1);
        rd(0x2200,false,0);
        rd(0x2400,false,1);
        rd(0x2200,false,1);
    }

    void report(const std::string& name) {
        check(memory.cas == INTEGRATION_CAS_LATENCY, "SDRAM CAS mode mismatch");
        check(memory.refreshes > 0 && memory.reads > 0, "missing SDRAM activity");
        std::cout << "PASS integration " << name << " " << CLOCK_HZ
                  << " Hz, transactions=" << transactions
                  << ", latest completion offset=" << latest_completion
                  << "/" << HALF-1 << ", SDRAM reads=" << memory.reads
                  << ", writes=" << memory.writes
                  << ", refreshes=" << memory.refreshes
                  << ", raster frames=" << raster.frames << "\n";
    }
};

} // namespace

int main(int argc, char** argv) {
    Verilated::commandArgs(argc, argv);
    Verilated::threadContextp()->threads(1);
    if (argc != 2) {
        std::cerr << "usage: integration_tests CASE\n";
        return 2;
    }
    const std::string name = argv[1];
    try {
        Harness harness;
        if (name == "wiring_reset") {
            harness.wiring_reset();
        } else {
            if      (name == "startup_prom") harness.startup_prom();
            else if (name == "local_io")     harness.local_io();
            else if (name == "memory_bus")   harness.memory_bus();
            else throw std::runtime_error("unknown integration case");
            harness.report(name);
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL integration " << name << ": " << e.what() << "\n";
        return 1;
    }
}
