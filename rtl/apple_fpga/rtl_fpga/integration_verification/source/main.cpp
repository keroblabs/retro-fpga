#include "rtl_model_sdram.h"
#include "rtl_model_vga.h"
#include "verilated.h"
#include "mmu_reference.h"
#include "iou_reference.h"
#include "cpu_bus.h" // SPI scheduler adapter, not a second CPU driver
#include "spi_controller.h"
#include "video_reference.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <optional>
#include <vector>
#include <cstdint>
#include <iomanip>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <iterator>
#include <utility>

extern "C" {
#include "rtl_cpu_65816.h"
#include "rom_download_stream.h"
char debug_temp_string[4096]={};
}

namespace {

constexpr unsigned CLOCK_HZ = INTEGRATION_CLOCK_HZ;
constexpr unsigned PERIOD = CLOCK_HZ == 100700000 ? 96 : 48;
constexpr unsigned HALF = PERIOD / 2;
constexpr unsigned FRAME_CLOCKS = 800 * 525 * (CLOCK_HZ / 25175000);
constexpr unsigned REFRESH_LIMIT = uint64_t(CLOCK_HZ) * INTEGRATION_REFI_NS / 1000000000;

// Capture only the public VGA pins using the canonical standalone VGA
// observer. The callback fires at retrace; never compare a partial frame.
static_assert(SDL_SCREEN_WIDTH==video::width*2 && SDL_SCREEN_HEIGHT==video::height*2);
static std::vector<uint16_t> captured(SDL_SCREEN_WIDTH*SDL_SCREEN_HEIGHT);
static void capture_frame(void*,uint16_t* pixels) {
    std::copy_n(pixels,captured.size(),captured.begin());
}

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
    unsigned refreshes = 0, reads = 0, writes = 0, cpu_read_commands = 0;
    unsigned startup_video_reads = 0, startup_high_reads = 0;
    unsigned last = 0, max_gap = 0, cas = 0;

    // Independent pin observer, not a second SDRAM model. Reconstruct
    // physical addresses from ACTIVE and column commands to score CPU
    // writes and distinguish ready-qualified CPU cache fills from video reads.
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
                if (!p.cpu_ready)
                    throw std::runtime_error("physical SDRAM WRITE before CPU ready");
                ++writes;
                ++write_commands;
                for (unsigned lane = 0; lane < 4; ++lane) {
                    if (!(p.SD_dqm & (1u << lane)))
                        byte_writes.push_back({word + lane,
                            uint8_t(p.SD_data__out >> (lane * 8))});
                }
            } else {
                ++reads;
                // During initialization the raw CPU clock already runs,
                // but no CPU slot is enabled until the public ready handoff.
                // The bridge's initial video read can therefore occur with
                // cpu_clk high. It is not a replayed CPU/cache request.
                if (!p.cpu_ready) {
                    ++startup_video_reads;
                    if (p.cpu_clk) ++startup_high_reads;
                    // Reset defaults to page 1 LORES, first source word.
                    // The startup fetch must not use a stale CPU/DMA address.
                    if (word != 0x800u)
                        throw std::runtime_error("unexpected pre-ready SDRAM READ word=" +
                            std::to_string(word) + " edge=" + std::to_string(edge));
                } else if (p.cpu_clk) {
                    ++cpu_read_commands;
                    cpu_reads.push_back(word);
                }
            }
        }
        if (edge - last > REFRESH_LIMIT)
            throw std::runtime_error("SDRAM refresh deadline missed");
    }
};

// Bounded external-pin history. No VCD, private RTL state or new
// simulation inputs. Keep only interesting edges so a long stress run
// uses constant storage and a failing phase retains its preceding slot.
struct BusTrace {
    struct Event {
        unsigned edge, addr, ba, cmd, cpu, ready, phase_ready, refresh, active;
        unsigned core_addr, rw, m1, done, valid, post, rise, fall;
    };
    std::array<Event,64> ring{};
    unsigned next=0, count=0;
    void add(const model_test_t& p,unsigned edge,bool post,bool rise,bool fall) {
        const unsigned cmd=(p.SD_cs<<3)|(p.SD_ras<<2)|(p.SD_cas<<1)|p.SD_we;
        ring[next]={edge,unsigned(p.SD_addr),unsigned(p.SD_ba),cmd,
                    unsigned(p.cpu_clk),unsigned(p.cpu_ready),unsigned(p.phase_ready),
                    unsigned(p.DEBUG_refresh),unsigned(p.DEBUG_active),
                    unsigned(p.core_addr),unsigned(p.core_rw),unsigned(p.core_m1),
                    unsigned(p.core_done),unsigned(p.core_rdata_valid),
                    unsigned(post),unsigned(rise),unsigned(fall)};
        next=(next+1)%ring.size();
        if(count<ring.size()) ++count;
    }
    void dump(unsigned rise_edge) const {
        std::cerr<<"Profile: clock="<<CLOCK_HZ<<" CAS="<<INTEGRATION_CAS_LATENCY
                 <<" tREFI="<<INTEGRATION_REFI_NS<<" half="<<HALF
                 <<" master clocks, CPU rise edge="<<rise_edge<<"\n";
        std::cerr<<"edge offset sample CPU CE(r/f) ready/phase_ready "
                    "core(addr,rw,m1,done,valid) SDRAM(cmd,ba,addr) refresh/active\n";
        static const char* names[]={"MRS","REF","PRE","ACT","WR","RD","BST","NOP",
                                    "INH","INH","INH","INH","INH","INH","INH","INH"};
        for(unsigned i=0;i<count;++i) {
            const auto& e=ring[(next+ring.size()-count+i)%ring.size()];
            std::cerr<<e.edge<<" "<<(int64_t(e.edge)-int64_t(rise_edge))
                     <<" "<<(e.post?"post":"pre")<<" "<<e.cpu
                     <<" "<<e.rise<<"/"<<e.fall<<" "<<e.ready<<"/"<<e.phase_ready
                     <<" $"<<std::hex<<e.core_addr<<std::dec
                     <<","<<e.rw<<","<<e.m1<<","<<e.done<<","<<e.valid
                     <<" "<<names[e.cmd]<<","<<e.ba<<",$"<<std::hex<<e.addr<<std::dec
                     <<" "<<e.refresh<<"/"<<e.active<<"\n";
        }
    }
};

struct Harness {
    BusTrace trace;
    model_test_t p;
    Driver spi_driver{p};
    bool allow_halt = false;
    unsigned dma_transactions = 0, spi_selector = 0, dma_status = 0;
    uint64_t checked_pixels = 0;
    unsigned checked_frames = 0;
    std::function<void()> complete_frame;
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
        // SpiController::finish uses read() to advance real time. While
        // running, execute neutral CPU cycles; while stopped, advance the
        // very same master-edge scheduler without fabricating transactions.
        spi_driver.advance = [this](uint16_t) {
            if (p.core_halted) {
                for (unsigned i=0; i<PERIOD; ++i) tick();
            } else {
                rd(0xc0f0);
            }
        };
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
        rtl_vga_bus_set_retrace_callback(capture_frame);
    }

    ~Harness() {
        rtl_vga_bus_set_retrace_callback(nullptr);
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
                ", read=" + std::to_string(p.core_rw) +
                ", SPI selector=" + std::to_string(spi_selector) +
                ", DMA status=" + std::to_string(dma_status) + "]");
    }

    // One master edge. Consume pre-edge enables and external SDRAM
    // commands, then evaluate the actual RTL posedge and settled pins.
    // The harness never assigns cpu_clk, phase enables, ready or done.
    void tick() {
        if (spi_driver.before_tick) {
            spi_driver.before_tick();
            p.eval();
        }
        const bool old_halt_request = p.core_halt_request;
        const bool rise = p.cpu_rise_ce;
        const bool fall = p.cpu_fall_ce;
        const bool ready = p.cpu_ready;
        const bool old_clk = p.cpu_clk;
        const unsigned edge = pins.clock_counter;
        const bool old_refresh=p.DEBUG_refresh, old_active=p.DEBUG_active;
        const bool old_phase_ready=p.phase_ready;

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
            const unsigned cmd=(p.SD_ras<<2)|(p.SD_cas<<1)|p.SD_we;
            if(rise || fall || (p.SD_cke && !p.SD_cs && cmd!=7))
                trace.add(p,edge,false,rise,fall);
            memory.sample(p, edge);
            const auto previous_frame=raster.frames;
            raster.sample(p);
            rtl_vga_bus_process(&pins);
            if (raster.frames!=previous_frame && complete_frame)
                complete_frame();
        }

        rtl_sdram_bus_process(&pins);
        p.clk = 1;
        p.eval();
        p.clk = 0;
        p.eval();
        ++pins.clock_counter;

        if (p.reset_n) {
            if(p.core_done || rise || fall || old_refresh!=bool(p.DEBUG_refresh) ||
               old_active!=bool(p.DEBUG_active) || old_phase_ready!=bool(p.phase_ready))
                trace.add(p,edge,true,rise,fall);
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
                trace.dump(last_rise);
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
            if (!allow_halt)
                check(!p.core_halt_request, "unexpected halt request");
            if (p.core_halted) {
                check(!p.core_done && !p.core_rdata_valid,
                      "DMA/idle response leaked to halted CPU");
                if (old_halt_request && !p.core_halt_request)
                    check(fall, "halt released outside physical fall");
            }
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
        const unsigned init_limit = pins.clock_counter + CLOCK_HZ / 100; // 10 ms relative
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

    // Reset the real RTL and the passive pin observers, never the SDRAM
    // allocation or independent byte scoreboard. The canonical pin model
    // resets bank/CAS/read pipeline state while retaining actual memory.
    void reboot() {
        check(!complete_frame,"disable frame scoring before reset");
        p.reset_n=0;
        p.core_halted=0; p.core_addr=0xc0f0; p.core_rw=1;
        p.core_m1=0; p.core_wdata=0; p.CAS_IN=0;
        p.eval();
        raster=Raster{};
        rtl_vga_bus_init(&pins,0);
        // Keep cumulative counts; reset only phase/refresh tracking and
        // the current transaction's physical observations.
        memory.tracking=false; memory.last=0; memory.row={};
        memory.cas=0; memory.clear_transaction();
        rises=falls=ready_rises=completions=last_rise=last_fall=0;
        ready_seen=false; neutral_smoke=true;
        mmu=MmuReference{}; iou=IouReference{};
        last_retired_edge=0; last_retired_address=0; last_retired_read=true;
        dma_status=0;
        const auto writes=memory.writes, reads=memory.cpu_read_commands;
        const auto video_reads=memory.startup_video_reads, high_reads=memory.startup_high_reads;
        begin_transactions();
        std::cout << "Reset startup: CPU reads=" << memory.cpu_read_commands-reads
                  << " writes=" << memory.writes-writes
                  << " pre-ready video reads=" << memory.startup_video_reads-video_reads
                  << " (raw CPU clock high=" << memory.startup_high_reads-high_reads
                  << ")\n";
        check(memory.writes==writes && memory.cpu_read_commands==reads,
              "memory command replay during reset startup");
        check(memory.startup_video_reads>video_reads,
              "missing legitimate pre-ready video fetch after reset");
        check_io(iou);
        check(!p.core_halt_request,"halt request retained across reset");
        rd(0xfffc,true,0); rd(0xfffd,true,0);
    }

    // The caller has staged one real CPU write or SPI DMA write and may
    // interrupt it before completion. Score only physical commands that
    // were actually sampled by the SDRAM model, including the case where
    // a write reached memory but the CPU/DMA had not retired.
    void interrupted_write(uint32_t logical,uint8_t value,bool committed) {
        check(memory.write_commands==(committed?1u:0u),
              "unexpected interrupted write command count");
        check(memory.byte_writes.size()==(committed?1u:0u),
              "unexpected interrupted write byte count");
        if(committed) {
            const auto& w=memory.byte_writes.front();
            check(w.address==physical(logical) && w.data==value,
                  "interrupted physical write address/data");
            expected.at(logical)=value;
        }
    }

    // Full CPU transaction, paced solely by the exposed physical phase
    // enables. Start in low phase, set pins before rise, hold through fall.
    // The reference predicts expected values but never drives responses.
    uint8_t access(Request req, std::optional<unsigned> expected_reads = {}) {
        check(p.cpu_ready && !p.cpu_clk && !p.core_halted,
              "CPU request must start running in ready low phase");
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

        if(count!=1) {
            std::cerr<<"CPU deadline: owner="<<(mapping.owner==Owner::Memory?"memory":
                       mapping.owner==Owner::Boot?"PROM":"local")
                     <<" logical=$"<<std::hex<<mapping.address
                     <<" physical=$"<<physical(mapping.address)<<std::dec
                     <<" instruction="<<req.instruction
                     <<" physical fills="<<memory.cpu_reads.size()
                     <<" writes="<<memory.write_commands<<"\n";
            trace.dump(rise_edge);
        }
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

    void cpu_banks() {
        begin_transactions();
        // Distinct values at the same addresses in every bank; read back
        // after all writes so an aliased bank cannot pass by reading itself.
        wr(0xc002); wr(0xc004);
        for (unsigned i=0;i<4;++i) wr(uint16_t(0x1800+i),uint8_t(0x10+i));
        wr(0x0010,0x11);
        wr(0xc003); wr(0xc005); wr(0xc009);
        for (unsigned bank=0;bank<16;++bank) {
            wr(0xc073,uint8_t(bank));
            for (unsigned i=0;i<4;++i)
                wr(uint16_t(0x1800+i),uint8_t(0x40+bank*4+i));
            wr(0x0010,uint8_t(0x80+bank));
            wr(0xbfff,uint8_t(0xe0+bank));
        }
        for (unsigned bank=0;bank<16;++bank) {
            wr(0xc073,uint8_t(bank));
            for (unsigned i=0;i<4;++i) rd(uint16_t(0x1800+i));
            rd(0x0010); rd(0xbfff);
        }
        wr(0xc008); wr(0xc002); wr(0xc004);
        rd(0x0010);
        for (unsigned i=0;i<4;++i) rd(uint16_t(0x1800+i));

        // Read and write mapping are independent. ALTZP and 80STORE
        // override the normal RAMRD/RAMWR choice on their own regions.
        wr(0xc073,3); wr(0xc005); wr(0x1810,0x5a);
        rd(0x1810); wr(0xc003); rd(0x1810);
        wr(0xc004); wr(0x1810,0x39); rd(0x1810);
        wr(0xc002); rd(0x1810);
        wr(0xc001); rd(0xc054); wr(0x0400,0x41); wr(0x2000,0x42);
        rd(0xc055); rd(0xc057); wr(0x0400,0x51); wr(0x2000,0x52);
        rd(0x0400); rd(0x2000); rd(0xc054); rd(0x0400); rd(0x2000);
        rd(0xc055); rd(0xc056); rd(0x2000); wr(0xc000); rd(0x0400);

        // Actual LC double strobe, both D000 halves, common E000 and
        // ALTZP-selected auxiliary LC. ROM/slot accesses remain real.
        for (unsigned aux : {0u,1u}) {
            wr(aux?0xc009:0xc008);
            rd(0xc082); rd(0xc083); rd(0xc083);
            wr(0xd123,uint8_t(0x61+aux)); wr(0xe123,uint8_t(0x71+aux));
            rd(0xc082); rd(0xc08b); rd(0xc08b);
            wr(0xd123,uint8_t(0x81+aux)); rd(0xd123); rd(0xe123);
            rd(0xc083); rd(0xd123); rd(0xe123);
            rd(0xc082); rd(0xd123);
        }
        wr(0xc008);
        for (unsigned slot=1;slot<=7;++slot) {
            rd(uint16_t(0xc000+slot*256)); rd(0xc800); rd(0xcfff);
        }
        wr(0xc007); rd(0xc100); rd(0xc800); wr(0xc006);
        wr(0xc00b); rd(0xc300); rd(0xc800); rd(0xcfff);

        // AUX15 is reserved after PROM handoff; the CPU aliases AUX0.
        wr(0xc046); wr(0xc003); wr(0xc005); wr(0xc073,15);
        wr(0x1800,0x92); rd(0x1800);
        wr(0xc073,0); rd(0x1800);
        wr(0xc073,14); rd(0x1800);
    }

    void report(const std::string& name) {
        check(memory.cas == INTEGRATION_CAS_LATENCY, "SDRAM CAS mode mismatch");
        check(memory.refreshes > 0 && memory.reads > 0, "missing SDRAM activity");
        std::cout << "PASS integration " << name << " " << CLOCK_HZ
                  << " Hz, transactions=" << transactions
                  << ", DMA transactions=" << dma_transactions
                  << ", latest completion offset=" << latest_completion
                  << "/" << HALF-1 << ", SDRAM reads=" << memory.reads
                  << ", writes=" << memory.writes
                  << ", refreshes=" << memory.refreshes
                  << ", startup video reads=" << memory.startup_video_reads
                  << ", startup reads during raw CPU high=" << memory.startup_high_reads
                  << ", max refresh gap=" << memory.max_gap << "/" << REFRESH_LIMIT
                  << ", raster frames=" << raster.frames
                  << ", pixel-checked frames=" << checked_frames
                  << ", VGA pixels checked=" << checked_pixels << "\n";
    }
};

// Reuse the accepted Phase 6B selectors and status ABI. This driver
// differs from Phase 6B in one essential respect: it never supplies a
// memory response or phase enable. All traffic goes through the real
// wrapper and physical SDRAM pin model.
constexpr unsigned CONTROL=9, LO=10, HI=11, BANK=12, DATA_IN=13,
                   DATA_OUT=15, STATUS=16;
constexpr unsigned HALT=1, MEMORY=2, INC=4, CLR=8, READ=16, WRITE=32;
constexpr unsigned GRANT=1, BUSY=2, RD_DONE=4, ERROR=8, MODE=16,
                   HALT_REQ=32, WR_DONE=64, FAULT=128;
constexpr unsigned DONE_MASK=RD_DONE|WR_DONE;

struct Dma {
    Harness& h;
    SpiController spi;
    unsigned mode=0;
    bool transfer_window=false;

    explicit Dma(Harness& harness):h(harness),spi(h.spi_driver) {
        h.allow_halt=true;
    }
    ~Dma() { h.allow_halt=false; }

    void equal(unsigned actual,unsigned wanted,const char* what) {
        h.check(actual==wanted,(std::string(what)+" expected="+
              std::to_string(wanted)+" actual="+std::to_string(actual)).c_str());
    }

    SpiReply frame(unsigned selector,uint8_t value=0) {
        const auto reads=h.memory.cpu_read_commands, writes=h.memory.writes;
        h.spi_selector=selector;
        // The canonical scheduler samples MISO before each rising SCLK,
        // including the legacy five-bit status preamble. Jitter is deliberate.
        auto reply=spi.exchange(selector,value,6,14,true);
        equal(reply.samples,14,"SPI wire sample count");
        if (!transfer_window) {
            equal(h.memory.cpu_read_commands,reads,"unsolicited high-slot SDRAM read");
            equal(h.memory.writes,writes,"unsolicited SDRAM write");
        }
        return reply;
    }

    unsigned status() {
        h.dma_status=frame(STATUS).data;
        return h.dma_status;
    }

    unsigned ownership() const { return GRANT|HALT_REQ|(mode?MODE:0); }

    void halt(unsigned target=0) {
        h.check(!h.p.core_halted && !h.p.core_halt_request,"already halted");
        const unsigned retained=status()&DONE_MASK;
        const auto data=frame(DATA_OUT).data;
        mode=target;
        frame(CONTROL,HALT|mode);
        h.check(h.p.core_halt_request,"missing halt request");
        equal(status(),retained|HALT_REQ|(mode?MODE:0),"grant before CPU ack");
        // Retire a real CPU operation while the request is asserted.
        h.rd(0xc0f0);
        h.check(!h.p.cpu_clk,"ack must follow actual CPU fall");
        h.p.core_halted=1;
        // A stopped CPU's stale address must not create mailbox writes.
        h.p.core_addr=0xc0f1;
        h.p.core_rw=0;
        h.p.core_wdata=0x99;
        h.p.core_m1=1;
        h.p.eval();
        equal(status(),retained|ownership(),"grant after CPU ack");
        equal(frame(DATA_OUT).data,data,"halt changed DMA result");
    }

    void target(unsigned target) {
        const auto old=status()&DONE_MASK;
        frame(CONTROL,HALT|target);
        mode=target;
        equal(status(),old|ownership(),"target selection");
        h.check_io(h.iou);
    }

    void resume() {
        const unsigned retained=status()&DONE_MASK;
        const auto data=frame(DATA_OUT).data;
        frame(CONTROL,0);
        equal(status(),retained,"release status");
        equal(frame(DATA_OUT).data,data,"resume changed result");
        h.check(!h.p.core_halt_request && !h.p.cpu_clk,"resume before safe release");
        // Stage neutral CPU pins before releasing the ack.
        h.p.core_addr=0xc0f0; h.p.core_rw=1;
        h.p.core_m1=0; h.p.core_wdata=0;
        h.p.core_halted=0; h.p.eval();
        h.rd(0xc0f0);
    }

    void idle(unsigned periods=4) {
        const auto reads=h.memory.cpu_read_commands,writes=h.memory.writes;
        while(periods--) for(unsigned n=0;n<PERIOD;++n) h.tick();
        equal(h.memory.cpu_read_commands,reads,"idle DMA high-slot read");
        equal(h.memory.writes,writes,"idle DMA physical write");
        h.check_io(h.iou);
    }

    void stage(uint32_t address,uint8_t data=0) {
        frame(LO,uint8_t(address)); frame(HI,uint8_t(address>>8));
        frame(BANK,uint8_t(address>>16)); frame(DATA_IN,data);
    }

    void await(unsigned done) {
        for(unsigned i=0;i<32;++i) {
            const auto s=status();
            h.check(!(s&(FAULT|ERROR)),"DMA command error/fault");
            equal(s&(GRANT|HALT_REQ|MODE),ownership(),"DMA lost ownership");
            if (!(s&BUSY) && (s&DONE_MASK)==done) return;
        }
        h.check(false,"DMA completion timeout");
    }

    uint8_t transfer(const Mapping& m,bool read,uint8_t data,
                     std::optional<uint8_t> wanted,unsigned extra=0,
                     std::optional<unsigned> reads={}) {
        h.check(h.p.core_halted && !transfer_window,"invalid DMA transfer window");
        h.memory.clear_transaction();
        transfer_window=true;
        frame(CONTROL,HALT|mode|(read?READ:WRITE)|extra);
        await(read?RD_DONE:WR_DONE);
        transfer_window=false;
        if (m.owner==Owner::Memory && !read) {
            equal(h.memory.write_commands,1,"DMA physical write command count");
            equal(unsigned(h.memory.byte_writes.size()),1,"DMA physical byte count");
            const auto& w=h.memory.byte_writes.front();
            equal(w.address,Harness::physical(m.address),"DMA physical write address");
            equal(w.data,data,"DMA physical write data");
            h.expected.at(m.address)=data;
        } else {
            equal(h.memory.write_commands,0,"DMA unexpected write");
            h.check(h.memory.byte_writes.empty(),"DMA unexpected byte write");
        }
        if (m.owner==Owner::Memory && read) {
            h.check(h.memory.cpu_reads.size()<=1,"DMA duplicate cache fill");
            for(auto addr:h.memory.cpu_reads)
                equal(addr,Harness::physical(m.address)&~uint32_t(3),"DMA physical read address");
        } else {
            h.check(h.memory.cpu_reads.empty(),"DMA unexpected cache fill");
        }
        if(reads) equal(unsigned(h.memory.cpu_reads.size()),*reads,"DMA cache hit/miss count");
        ++h.dma_transactions;
        if (!read) return 0;
        auto result=frame(DATA_OUT).data;
        if(wanted) equal(result,*wanted,"DMA read result");
        equal(frame(DATA_OUT,0xff).data,result,"DMA result read must be non-destructive");
        return result;
    }

    uint8_t mapped(Request req,std::optional<uint8_t> override_read={},
                   std::optional<unsigned> reads={}) {
        h.check(mode==0,"mapped DMA in direct mode");
        auto m=h.mmu.predict(req,h.boot_rom);
        auto wanted=m.local_data;
        if (m.owner==Owner::Memory && req.read)
            wanted=h.expected.at(m.address);
        else if (m.owner==Owner::Local && req.read) {
            auto io=h.iou.read_value(req,h.p.v_blanking,h.p.CAS_IN);
            if(io) wanted=io;
            // C019 is time dependent; exact rise sampling is tested in 6C-1.
            if(req.address==0xc019) wanted.reset();
        }
        if(override_read) wanted=override_read;
        stage(req.address,req.data);
        auto result=transfer(m,req.read,req.data,wanted,0,reads);
        h.mmu.commit(req); h.iou.commit(req);
        h.check_io(h.iou);
        return result;
    }

    uint8_t rd(uint16_t address,std::optional<uint8_t> value={},
               std::optional<unsigned> reads={}) {
        return mapped({address,true,0,false},value,reads);
    }
    void wr(uint16_t address,uint8_t value=0) { mapped({address,false,value,false}); }

    uint8_t direct(uint32_t address,bool read,uint8_t data=0,
                   unsigned extra=0,std::optional<unsigned> reads={}) {
        h.check(mode==MEMORY,"direct DMA in mapped mode");
        if(extra&INC) frame(DATA_IN,data);
        else stage(address,data);
        auto wanted=read?std::optional<uint8_t>(h.expected.at(address)):std::nullopt;
        auto result=transfer({Owner::Memory,address,{}},read,data,wanted,extra,reads);
        h.check_io(h.iou); // direct memory cannot have Apple I/O side effects
        return result;
    }

    void reject(unsigned command) {
        const auto before=status();
        frame(CONTROL,uint8_t(command));
        equal(status(),before|ERROR,"invalid DMA command");
        h.check_io(h.iou);
    }
    void clear() {
        const auto before=status();
        frame(CONTROL,HALT|mode|CLR);
        equal(status(),before&~ERROR,"DMA error clear");
    }
};

void dma_mapped(Harness& h) {
    h.begin_transactions();
    Dma a(h);
    a.stage(0x400,0x41);
    a.reject(HALT|WRITE); a.frame(CONTROL,CLR);
    a.halt();
    a.reject(READ); a.reject(HALT|MEMORY|READ); a.clear();
    a.idle(8);
    a.equal(a.frame(5).status,0,"stale halted CPU mailbox");
    for(unsigned address:{0xff00u,0xff27u,0xfffcu,0xfffdu}) a.rd(uint16_t(address));
    a.rd(0xc030); a.wr(0xc021);
    for(unsigned sw=0xc050;sw<=0xc05f;++sw) a.rd(uint16_t(sw));
    for(unsigned sw=0xc000;sw<=0xc00f;++sw) a.wr(uint16_t(sw));
    for(unsigned sw=0xc011;sw<=0xc01f;++sw) a.rd(uint16_t(sw));
    a.wr(0xc000); a.wr(0xc003); a.wr(0xc005); a.wr(0xc009);
    for(unsigned bank=0;bank<16;++bank) {
        a.wr(0xc073,uint8_t(bank));
        a.wr(0x1800,uint8_t(0x40+bank)); a.wr(0x0010,uint8_t(0x80+bank));
    }
    for(unsigned bank=0;bank<16;++bank) {
        a.wr(0xc073,uint8_t(bank)); a.rd(0x1800); a.rd(0x0010);
    }
    a.wr(0xc073,14);
    a.rd(0xc082); a.rd(0xc083); a.rd(0xc083);
    a.wr(0xd123,0xa3); a.rd(0xd123);
    a.rd(0xc082); a.rd(0xc08b); a.rd(0xc08b);
    a.wr(0xd123,0xb3); a.rd(0xd123);
    a.rd(0xc083); a.rd(0xd123);
    a.rd(0xc082);
    for(unsigned slot=1;slot<=7;++slot) {
        a.rd(uint16_t(0xc000+slot*256)); a.rd(0xc800); a.rd(0xcfff);
    }
    a.resume();
    h.rd(0x1800); h.rd(0x0010);
    h.rd(0xc013); h.rd(0xc014); h.rd(0xc016);
}

void dma_direct(Harness& h) {
    h.begin_transactions();
    Dma a(h);
    a.halt(MEMORY);
    // All four physical byte lanes in each bank, including interleaved
    // MAIN/AUX0 and linear AUX1-15. Read after every bank is populated.
    for(unsigned bank=0;bank<17;++bank) {
        for(unsigned i=0;i<4;++i)
            a.direct((bank<<16)|0x1800|i,false,uint8_t(bank*4+i+1));
        for(unsigned offset:{0u,0xc030u,0xc046u,0xc051u,0xc073u,0xffffu})
            a.direct((bank<<16)|offset,false,uint8_t(bank^offset^0x5a));
    }
    for(unsigned bank=0;bank<17;++bank) {
        for(unsigned i=0;i<4;++i) a.direct((bank<<16)|0x1800|i,true);
        for(unsigned offset:{0u,0xc030u,0xc046u,0xc051u,0xc073u,0xffffu})
            a.direct((bank<<16)|offset,true);
    }
    // Continuation across the interleaved-to-linear bank boundary too.
    for(uint32_t start:{0xfffeu,0x1fffeu}) {
        a.direct(start,false,0x31);
        for(unsigned i=1;i<=5;++i) a.direct(start+i,false,uint8_t(0x31+i),INC);
        a.direct(start,true);
        for(unsigned i=1;i<=5;++i) a.direct(start+i,true,0,INC);
    }
    a.direct(0x10ffff,true);
    a.reject(HALT|MEMORY|READ|INC); a.clear();
    a.stage(0x110000); a.reject(HALT|MEMORY|READ); a.clear();
    a.stage(0xffffff); a.reject(HALT|MEMORY|WRITE); a.clear();

    // Direct memory writes at C0xx did not touch the IOU or disable PROM.
    a.direct(0x10fffc,false,0x12);
    a.target(0);
    a.rd(0xc01a,0); a.rd(0xc013,0); a.rd(0xfffc);
    a.stage(0x10000); a.reject(HALT|READ); a.clear();
    a.wr(0xc046); a.rd(0xfffc,0x12);
    a.target(MEMORY);
    a.stage(0x100000,0x99); a.reject(HALT|MEMORY|WRITE); a.clear();
    a.direct(0x100000,true);
    a.direct(0xfffff,false,0x75);
    a.reject(HALT|MEMORY|WRITE|INC); a.clear();
    a.target(0);
    a.wr(0xc003); a.wr(0xc005); a.wr(0xc073,15);
    a.wr(0x1800,0x5b); a.rd(0x1800);
    a.target(MEMORY);
    a.equal(a.direct(0x011800,true),0x5b,"post-boot mapped AUX15 alias");
    a.direct(0x101800,true);
    a.resume();
    h.rd(0x1800);
}

void dma_coherence(Harness& h) {
    h.begin_transactions();
    Dma a(h);
    for(unsigned bank:{0u,1u,5u}) {
        h.wr(0xc073,uint8_t(bank?bank-1:0));
        h.wr(bank?0xc003:0xc002); h.wr(bank?0xc005:0xc004);
        const uint32_t base=(bank<<16)|0x2400;
        h.wr(0x2400,0x21); h.wr(0x2401,0x32);
        h.rd(0x2400,false,1); h.rd(0x2400,false,0);
        h.rd(0x2400,true,1); h.rd(0x2400,true,0);
        a.halt();
        // CPU wrote the byte and warmed both caches. Mapped DMA shares
        // data cache; the write must invalidate both data/instruction tags.
        a.rd(0x2400,0x21,0); a.wr(0x2400,0x43);
        a.rd(0x2400,0x43,1); a.rd(0x2400,0x43,0);
        a.resume();
        h.rd(0x2400,true,1); h.rd(0x2400,true,0);
        h.rd(0x2400,false,0); h.rd(0x2401);
        // Warm both again, then exercise direct memory DMA independently.
        a.halt(MEMORY);
        a.direct(base,true,0,0,0);
        a.direct(base,false,0xea);
        a.resume();
        h.rd(0x2400,false,1); h.rd(0x2400,false,0);
        h.rd(0x2400,true,1); h.rd(0x2400,true,0);
        h.rd(0x2401);
        // Conflict is 1 KiB physical, i.e. 512 MAIN/AUX0 logical
        // bytes or 1024 linear-bank bytes.
        const uint16_t conflict=bank<=1?0x2600:0x2800;
        h.rd(conflict,false,1); h.rd(0x2400,false,1);
        h.rd(conflict,true,1); h.rd(0x2400,true,1);
    }
}

void dma_peripherals(Harness& h) {
    h.begin_transactions();
    Dma a(h);
    a.halt();
    a.frame(1,0xa5); a.frame(2,0xd3);
    a.equal(a.frame(5).status,6,"halted RX/KBD pending flags");
    a.rd(0xc0f3,0x80); a.rd(0xc0f2,0xa5); a.rd(0xc0f3,0);
    a.rd(0xc000,0xd3); a.wr(0xc010); a.rd(0xc000,0x53);
    a.wr(0xc0f1,0x69);
    a.equal(a.frame(5).status,1,"halted TX pending flag");
    a.equal(a.frame(0).data,0x69,"halted mailbox TX");
    a.equal(a.frame(5).status,0,"mailbox flags after consumption");
    a.frame(8,7); a.rd(0xc061,0x80); a.rd(0xc062,0x80); a.rd(0xc063,0x80);

    a.frame(3,255); a.rd(0xc070); a.rd(0xc064,0x80);
    a.target(MEMORY);
    a.frame(1,0x42); a.frame(2,0xc1);
    a.idle(13*256+8);
    a.equal(a.frame(5).status,6,"direct-mode legacy pending flags");
    // A complete physical frame while halted, with real refresh/video
    // reads but no high-slot reads, writes, or CPU completions.
    const unsigned deadline=h.pins.clock_counter+3*FRAME_CLOCKS;
    const auto before=h.raster.frames;
    while(h.raster.frames==before && h.pins.clock_counter<deadline) a.idle(1);
    h.check(h.raster.frames>before,"no complete raster during halt");
    a.target(0);
    a.rd(0xc064,0); a.rd(0xc0f2,0x42); a.rd(0xc000,0xc1); a.wr(0xc010);
    a.equal(a.frame(5).status,0,"halted legacy pending flags not cleared");
    a.resume();
    h.rd(0xc01a);
}

// Phase 6C-3: generate the independent logical patterns with normal
// Apple CPU/SPI writes; compare the completed VGA capture to the same
// reference used in the standalone video suite. Neither the reference
// nor its expected byte patterns can drive DUT video or memory pins.
using video::Scenario;
using video::Mode;
using video::Pattern;
using video::Font;

Scenario scenario(const char* name) {
    for(unsigned i=0;i<video::scenario_count;++i)
        if(std::string(video::scenarios[i].name)==name) return video::scenarios[i];
    throw std::runtime_error("unknown video scenario");
}

Font load_font(Harness& h) {
    Font font{};
    std::ifstream f(INTEGRATION_CHAR_ROM);
    unsigned value;
    for(auto& byte:font) {
        h.check(bool(f>>std::hex>>value) && value<=255,"invalid character ROM fixture");
        byte=uint8_t(value);
    }
    h.check(!(f>>value),"extra character ROM bytes");
    return font;
}

// Both Harness and Dma implement the same Apple read/write commands.
// The latter goes through real SPI and CPU-mapped DMA, not the direct bus.
// Colour is always enabled for graphics by apple_system. Text forces mono.
// Keep TEXT/HIRES mutually exclusive for the reference's supported modes.
template<typename Bus>
void apple_mode(Bus& b,const Scenario& s) {
    b.wr(0xc000); // disable 80STORE before explicit page selection
    b.rd(s.mode==Mode::Hires?0xc057:0xc056);
    b.rd(s.mode==Mode::Text?0xc051:0xc050);
    b.rd(s.mixed?0xc053:0xc052);
    b.rd(s.page2?0xc055:0xc054);
    b.wr(s.text80?0xc00d:0xc00c);
    b.wr(s.alternate?0xc00f:0xc00e);
    b.rd(s.wide?0xc05e:0xc05f);
}

template<typename Bus>
void apple_bank(Bus& b,bool aux) {
    b.wr(0xc000); b.wr(0xc008); b.wr(0xc073,0);
    b.wr(aux?0xc003:0xc002); b.wr(aux?0xc005:0xc004);
}

// Visit independent logical addresses and values. The caller decides
// whether to issue normal CPU writes, mapped SPI DMA or direct SPI DMA.
template<typename Write>
void pattern_bank(const Scenario& s,bool aux,Write write) {
    if(s.mode==Mode::Hires) {
        for(unsigned line=0;line<(s.mixed?160u:192u);++line)
            for(unsigned col=0;col<40;++col)
                write(video::address(s,true,line,col,aux),video::hires_byte(s,line,col,aux));
    }
    if(s.mode!=Mode::Hires || s.mixed) {
        for(unsigned row=s.mixed?20u:0u;row<24;++row)
            for(unsigned col=0;col<40;++col)
                write(video::address(s,false,row*8,col,aux),
                    s.mode==Mode::Text || s.mixed?video::text_byte(s,row,col,aux):
                                                video::lores_byte(s,row,col,aux));
    }
}

void cpu_pattern(Harness& h,const Scenario& s) {
    for(bool aux:{false,true}) {
        apple_bank(h,aux);
        pattern_bank(s,aux,[&](uint32_t addr,uint8_t data){h.wr(uint16_t(addr),data);});
    }
    apple_bank(h,false);
}

// Never advance a free-running CPU with an unscored/stale request.
// Neutral C019 reads also keep checking the real blanking status at rise.
// While halted use the same physical scheduler via Dma::idle.
void advance_video(Harness& h,unsigned count,Dma* a=nullptr) {
    const unsigned target=h.raster.frames+count;
    const unsigned deadline=h.pins.clock_counter+(count+2)*FRAME_CLOCKS;
    while(h.raster.frames<target && h.pins.clock_counter<deadline) {
        if(a) a->idle(1); else h.rd(0xc019);
    }
    h.check(h.raster.frames==target && h.p.v_blanking,"video retrace timeout");
}

void compare_video(Harness& h,const Font& font,const Scenario& s,
                   const char* label,const Scenario* upper=nullptr,unsigned split=0) {
    h.check(h.raster.frames>0,"no complete captured raster");
    unsigned errors=0, lit=0;
    // AllGlyphs normal uses flash-sensitive bytes. The directed case is
    // bounded to the initial phase; ALTCHAR and baseline patterns do not
    // depend on flash state.
    if((s.pattern==Pattern::AllGlyphs && !s.alternate) ||
       (upper && upper->pattern==Pattern::AllGlyphs && !upper->alternate))
        h.check(h.raster.frames<15,"normal glyph test crossed flash phase");
    for(unsigned y=0;y<video::height;++y)
        for(unsigned x=0;x<video::width;++x) {
            const auto want=video::pixel(upper && y<split?*upper:s,font,x,y,false);
            lit+=want!=0;
            for(unsigned dy=0;dy<2;++dy)
                for(unsigned dx=0;dx<2;++dx) {
                    const auto got=captured[(y*2+dy)*SDL_SCREEN_WIDTH+x*2+dx];
                    if(got!=want) {
                        if(errors<8)
                            std::cerr<<label<<" VGA("<<x<<","<<y<<") expected=$"
                                     <<std::hex<<want<<" actual=$"<<got<<std::dec
                                     <<" frame="<<h.raster.frames<<"\n";
                        ++errors;
                    }
                }
        }
    h.check(lit!=0,"invalid all-black video reference");
    std::cout<<"Video "<<label<<": "<<errors<<" mismatches in "
             <<video::width*video::height<<" VGA pixels (4 captured samples each)\n";
    h.check(errors==0,"integrated VGA pixel mismatch");
    ++h.checked_frames;
    h.checked_pixels+=video::width*video::height;
}

void settled(Harness& h,const Font& font,const Scenario& s,const char* label,Dma* a=nullptr) {
    // May be called during preload/active scanning. Discard the first
    // possibly partial old frame; compare the subsequent complete frame.
    advance_video(h,2,a);
    compare_video(h,font,s,label);
}

void next_mode(Harness& h,const Font& font,const Scenario& s,const char* label) {
    h.check(h.p.v_blanking,"static switch outside vertical blanking");
    apple_mode(h,s);
    h.check(h.p.v_blanking,"static switch crossed vertical blanking");
    advance_video(h,1);
    compare_video(h,font,s,label);
}

// Wait using genuine CPU transactions; the 24-pixel bus period means
// the switch is issued at or up to 23 pixels after the requested point.
// Both are well inside the documented next-source-line prefetch window.
void active_at(Harness& h,unsigned y,unsigned x) {
    const unsigned frame=h.raster.frames,target=y*video::width+x+1;
    h.check(h.raster.synced && h.raster.active<target,"active target already passed");
    const unsigned deadline=h.pins.clock_counter+FRAME_CLOCKS;
    while(h.raster.active<target && h.pins.clock_counter<deadline) {
        h.rd(0xc019);
        h.check(h.raster.frames==frame,"missed active raster target");
    }
    h.check(h.raster.active>=target && h.raster.active<target+24 &&
            !h.p.v_blanking,"active raster target timeout");
}

void video_text(Harness& h) {
    h.begin_transactions();
    const Font font=load_font(h);
    auto a=scenario("text40"),b=scenario("text40_page2");
    // AllGlyphs ignores page number; give page 2 a different pattern
    // so selecting the wrong page cannot accidentally pass.
    a.pattern=Pattern::AllGlyphs;
    cpu_pattern(h,a); cpu_pattern(h,b);
    apple_mode(h,a); settled(h,font,a,"text40-page1");
    a.text80=a.wide=true;
    next_mode(h,font,a,"text80-page1");
    a.alternate=true;
    next_mode(h,font,a,"text80-alt-page1");
    b.text80=b.wide=b.alternate=true;
    next_mode(h,font,b,"text80-alt-page2");
    b.text80=b.wide=false;
    next_mode(h,font,b,"text40-alt-page2");
    // 80STORE masks video PAGE2 but retains the raw MMU PAGE2 status.
    // The CPU must also write AUX0 $0400 even with RAMWR cleared.
    h.wr(0xc001); h.rd(0xc01c);
    a.text80=a.wide=false;
    advance_video(h,1);
    compare_video(h,font,a,"80store-masks-video-page2");
    h.wr(0xc073,0); h.wr(0xc004);
    const auto addr=video::address(a,false,0,0,true);
    const uint8_t original=video::text_byte(a,0,0,true);
    h.wr(0x0400,uint8_t(original^0x1f));
    h.rd(0x0400);
    h.check(h.expected.at(addr)==uint8_t(original^0x1f),"80STORE AUX write");
    h.wr(0x0400,original);
    h.wr(0xc000);
    advance_video(h,1);
    compare_video(h,font,b,"80store-release-page2");
}

void video_graphics(Harness& h) {
    h.begin_transactions();
    const Font font=load_font(h);
    auto lo=scenario("lores"),lo2=scenario("double_lores");
    lo.color=true;
    cpu_pattern(h,lo); cpu_pattern(h,lo2);
    apple_mode(h,lo); settled(h,font,lo,"lores-page1");
    lo.wide=lo.text80=true;
    next_mode(h,font,lo,"double-lores-page1");
    next_mode(h,font,lo2,"double-lores-page2");
    lo2.wide=lo2.text80=false;
    next_mode(h,font,lo2,"lores-page2");

    auto hi=scenario("hires_color"),hi2=hi;
    hi.page2=false; hi2.page2=true;
    cpu_pattern(h,hi); cpu_pattern(h,hi2);
    auto t=scenario("text40"),t2=scenario("text40_page2");
    cpu_pattern(h,t); cpu_pattern(h,t2);
    apple_mode(h,hi); settled(h,font,hi,"hgr-page1");
    next_mode(h,font,hi2,"hgr-page2");
    hi.wide=hi.text80=true; hi2.wide=hi2.text80=true;
    next_mode(h,font,hi,"dhgr-page1");
    next_mode(h,font,hi2,"dhgr-page2");
    hi2.mixed=true; hi2.alternate=true;
    next_mode(h,font,hi2,"mixed80-page2");
    hi2.wide=hi2.text80=false;
    next_mode(h,font,hi2,"mixed40-page2");
    // 80COL alone does not force DHGR when AN3 is high.
    hi.text80=true; hi.wide=false;
    apple_mode(h,hi);
    advance_video(h,1);
    compare_video(h,font,hi,"80col-an3-inhibits-dhgr");
}

void live_split(Harness& h,const Font& font,const Scenario& from,const Scenario& to,
                const char* label) {
    // Source 76 displayed, source 77 already fetching. All switch
    // transactions finish before source 78 starts. No excluded pixels.
    active_at(h,200,100);
    const unsigned writes=h.memory.writes;
    apple_mode(h,to);
    h.check(h.raster.active<201*video::width,"mode commands missed source-line window");
    h.check(h.memory.writes==writes,"soft switch wrote screen RAM");
    advance_video(h,1);
    compare_video(h,font,to,label,&from,204);
    advance_video(h,1);
    compare_video(h,font,to,"settled-after-live-switch");
}

void cpu_text_row(Harness& h,const Scenario& s,unsigned row) {
    for(bool aux:{false,true}) {
        apple_bank(h,aux);
        for(unsigned col=0;col<40;++col)
            h.wr(uint16_t(video::address(s,false,row*8,col,aux)),video::text_byte(s,row,col,aux));
    }
    apple_bank(h,false);
}

void scroll_text(Harness& h,const Scenario& s) {
    // Real CPU read/modify/write traffic, not a re-render of a fixture.
    for(bool aux:{false,true}) {
        apple_bank(h,aux);
        for(unsigned row=0;row<23;++row)
            for(unsigned col=0;col<40;++col) {
                auto value=h.rd(uint16_t(video::address(s,false,(row+1)*8,col,aux)));
                h.wr(uint16_t(video::address(s,false,row*8,col,aux)),value);
            }
        for(unsigned col=0;col<40;++col)
            h.wr(uint16_t(video::address(s,false,23*8,col,aux)),0xa0);
    }
    apple_bank(h,false);
}

void video_live(Harness& h) {
    h.begin_transactions();
    const Font font=load_font(h);
    auto a=scenario("text80"),b=scenario("text40_page2"),hi=scenario("dhires_color");
    b.wide=b.text80=true;
    cpu_pattern(h,a); cpu_pattern(h,b); cpu_pattern(h,hi);
    apple_mode(h,a); settled(h,font,a,"live-initial");
    live_split(h,font,a,hi,"text80-to-dhgr");
    auto narrow=hi; narrow.wide=narrow.text80=false;
    live_split(h,font,hi,narrow,"dhgr-to-hgr");
    live_split(h,font,narrow,a,"hgr-to-text80");
    live_split(h,font,a,b,"text-page2");
    live_split(h,font,b,a,"text-page1");

    // Change a row already scanned and a distant row not fetched yet.
    // Exact mixed old/new frame, then both edits in the settled frame.
    active_at(h,200,100);
    auto edited=a; edited.edits=3;
    cpu_text_row(h,edited,3); cpu_text_row(h,edited,20);
    h.check(h.raster.active<300*video::width,"text edits missed late row window");
    advance_video(h,1);
    compare_video(h,font,edited,"active-text-writes",&a,200);
    advance_video(h,1);
    compare_video(h,font,edited,"settled-text-writes");
    cpu_text_row(h,a,3); cpu_text_row(h,a,20);
    settled(h,font,a,"restored-text");
    scroll_text(h,a);
    auto scrolled=a; scrolled.scroll_rows=1;
    settled(h,font,scrolled,"cpu-scroll80");

    // Analogous early and late HGR line edits through CPU memory.
    apple_mode(h,narrow); settled(h,font,narrow,"hgr-before-writes");
    active_at(h,200,100);
    auto changed=narrow; changed.edits=3;
    for(bool aux:{false,true}) {
        apple_bank(h,aux);
        for(unsigned line:{24u,160u})
            for(unsigned col=0;col<40;++col)
                h.wr(uint16_t(video::address(changed,true,line,col,aux)),
                     video::hires_byte(changed,line,col,aux));
    }
    apple_bank(h,false);
    h.check(h.raster.active<300*video::width,"HGR edits missed late line window");
    advance_video(h,1);
    compare_video(h,font,changed,"active-hgr-writes",&narrow,200);
    advance_video(h,1);
    compare_video(h,font,changed,"settled-hgr-writes");
}

void video_dma(Harness& h) {
    h.begin_transactions();
    const Font font=load_font(h);
    auto s=scenario("text80_alt_page2");
    Dma a(h);
    a.halt();
    // Entire MAIN page by mapped DMA, entire AUX0 page by direct DMA;
    // neither bank is preloaded through the CPU or SDRAM model.
    apple_bank(a,false);
    pattern_bank(s,false,[&](uint32_t addr,uint8_t data){a.wr(uint16_t(addr),data);});
    a.target(MEMORY);
    pattern_bank(s,true,[&](uint32_t addr,uint8_t data){a.direct(addr,false,data);});
    a.target(0);
    apple_mode(a,s);
    settled(h,font,s,"spi-mapped-main-direct-aux-text80",&a);

    // Check the first complete frame after a mapped soft-switch while halted.
    // Start in blanking, with a frame of CPU halt and SPI traffic between
    // captures; legacy mailbox publication must not disturb pixels.
    auto narrow=s; narrow.wide=narrow.text80=false;
    a.wr(0xc00c);
    a.frame(1,0x42); a.frame(2,0xc1);
    a.equal(a.frame(5).status,6,"halted mailbox during video");
    advance_video(h,1,&a);
    compare_video(h,font,narrow,"mapped-dma-text40");
    a.rd(0xc0f2,0x42); a.rd(0xc000,0xc1); a.wr(0xc010);
    a.wr(0xc00d);
    settled(h,font,s,"mapped-dma-return-text80",&a);
    a.resume();
    settled(h,font,s,"same-frame-after-resume");
}

void video_aux_isolation(Harness& h) {
    h.begin_transactions();
    const Font font=load_font(h);
    auto text=scenario("text80"),hi=scenario("dhires_color");
    cpu_pattern(h,text); cpu_pattern(h,hi);
    apple_mode(h,text); settled(h,font,text,"aux-isolation-initial");
    h.wr(0xc005); h.wr(0xc003);
    // AUX1..AUX15 receive deliberately different bytes at visible
    // screen locations. The video path must still read only MAIN/AUX0.
    for(unsigned bank=1;bank<16;++bank) {
        h.wr(0xc073,uint8_t(bank));
        for(unsigned offset:{0x400u,0x401u,0x7f7u,0x800u,0x2000u,0x2001u,0x3ff7u})
            h.wr(uint16_t(offset),uint8_t(bank*13+offset));
        h.rd(0x400); h.rd(0x2000);
    }
    settled(h,font,text,"text80-ignores-selected-aux15");
    apple_mode(h,hi);
    settled(h,font,hi,"dhgr-ignores-selected-aux15");
    Dma a(h);
    a.halt(MEMORY);
    for(unsigned bank=2;bank<17;++bank)
        for(unsigned offset:{0x400u,0x401u,0x2000u,0x2001u})
            a.direct((bank<<16)|offset,false,uint8_t(0x80+bank));
    settled(h,font,hi,"dhgr-ignores-direct-aux-writes",&a);
    a.resume();
    apple_mode(h,text);
    settled(h,font,text,"text80-ignores-direct-aux-writes");
}

// Phase 6C-4: bounded deterministic mixed traffic, using only accepted
// external interfaces. The workload counter excludes SPI wait/neutral
// cycles, MMU configuration and frame waits; 50,000 actual data requests.
struct Random {
    uint32_t state=0x65c02a11u;
    uint32_t next() {
        state^=state<<13; state^=state>>17; state^=state<<5; return state;
    }
};

template<typename Bus>
void select_bank(Bus& b,unsigned bank) {
    b.wr(0xc000); b.wr(0xc008);
    b.wr(0xc073,uint8_t(bank?bank-1:0));
    b.wr(bank?0xc003:0xc002); b.wr(bank?0xc005:0xc004);
}

void stress_mixed(Harness& h) {
    h.begin_transactions();
    const Font font=load_font(h);
    auto screen=scenario("text80"),other=scenario("text40_page2");
    other.wide=other.text80=true;
    cpu_pattern(h,screen); cpu_pattern(h,other);
    apple_mode(h,screen); settled(h,font,screen,"stress-initial");
    Dma a(h);
    Random rng;
    unsigned cpu=0,mapped=0,direct=0,hits=0,misses=0,mask=0;
    unsigned reads=0,writes=0;
    const auto initial_frames=h.checked_frames;
    h.complete_frame=[&]{compare_video(h,font,screen,"stress-live");};
    auto offset=[&]() -> uint16_t {
        const auto r=rng.next();
        // Hot set, cache-index conflicts, and broad non-display RAM.
        // No location aliases text/graphics memory in any bank.
        switch(r&3) {
        case 0: return uint16_t(0x1800+((r>>8)&7));
        case 1: return uint16_t(0x1800+((r>>8)&7)+0x400);
        default:return uint16_t(0x6000+((r>>8)&0x1fff));
        }
    };
    for(unsigned batch=0;batch<100;++batch) {
        const unsigned bank=batch%17;
        mask|=1u<<bank;
        select_bank(h,bank);
        // SPI publication overlaps actual CPU memory cycles; finish()
        // advances only neutral transactions if more wire edges remain.
        a.spi.start(1,uint8_t(batch),6,14,0,true,true);
        for(unsigned i=0;i<400;++i) {
            const uint16_t addr=offset();
            if((i%20)==0) {
                // First read followed by guaranteed same-cache hit.
                const bool instruction=bool(rng.next()&1);
                h.rd(addr,instruction); h.last_cpu_reads?++misses:++hits;
                h.rd(addr,instruction,0); ++hits;
                cpu+=2; reads+=2; ++i;
            } else if(rng.next()&1) {
                h.wr(addr,uint8_t(rng.next())); ++writes; ++cpu;
            } else {
                h.rd(addr,bool(rng.next()&1)); h.last_cpu_reads?++misses:++hits;
                ++reads; ++cpu;
            }
        }
        a.spi.finish();
        a.equal(a.frame(5).status,2,"concurrent CPU/SPI RX pending");
        a.equal(h.rd(0xc0f2),uint8_t(batch),"concurrent CPU/SPI mailbox data");
        a.equal(a.frame(5).status,0,"concurrent CPU/SPI RX consumed");

        // Mapped DMA shares CPU state and data cache. Direct DMA bypasses
        // the MMU but must invalidate the exact same physical cache tags.
        constexpr uint16_t probe=0x1800;
        h.rd(probe,false); h.rd(probe,true);
        a.halt();
        for(unsigned i=0;i<50;++i) {
            const auto addr=offset();
            if(rng.next()&1) {a.wr(addr,uint8_t(rng.next())); ++writes;}
            else {a.rd(addr); ++reads;}
            ++mapped;
        }
        a.wr(probe,uint8_t(batch^0xa5));
        a.target(MEMORY);
        const uint32_t base=bank<<16;
        a.direct(base|probe,true);
        for(unsigned i=0;i<50;++i) {
            const uint32_t addr=base|offset();
            if(rng.next()&1) {a.direct(addr,false,uint8_t(rng.next())); ++writes;}
            else {a.direct(addr,true); ++reads;}
            ++direct;
        }
        a.direct(base|probe,false,uint8_t(batch^0x5a));
        // Legacy TX/RX/KBD alongside the same DMA traffic, no phantom
        // CPU mailbox writes from the deliberately stale halted pins.
        a.frame(1,0x42); a.frame(2,0xc1);
        a.equal(a.frame(5).status,6,"stress halted pending flags");
        a.target(0);
        a.rd(0xc0f2,0x42); a.rd(0xc000,0xc1); a.wr(0xc010);
        a.wr(0xc0f1,0x69);
        a.equal(a.frame(0).data,0x69,"stress halted TX");
        a.equal(a.frame(5).status,0,"stress halted mailbox cleanup");
        a.resume();
        h.rd(probe,false,1); h.rd(probe,false,0);
        h.rd(probe,true,1); h.rd(probe,true,0);

        // Controlled video changes between traffic batches. Compare the
        // first full new frame after a vblank switch; no stable-frame
        // comparisons are silently omitted during the mixed workload.
        if(batch%25==24) {
            advance_video(h,1);
            h.complete_frame={};
            std::swap(screen,other);
            apple_mode(h,screen);
            advance_video(h,1);
            compare_video(h,font,screen,"stress-page-switch");
            auto edited=screen; edited.edits^=1;
            // Restore/set the entire changed character row via real CPU
            // writes in blanking, before that row's next prefetch.
            cpu_text_row(h,edited,3);
            h.check(h.p.v_blanking,"stress row update missed blanking");
            screen=edited;
            advance_video(h,1);
            compare_video(h,font,screen,"stress-screen-update");
            h.complete_frame=[&]{compare_video(h,font,screen,"stress-live");};
        }
    }
    advance_video(h,2);
    h.complete_frame={};
    h.check(cpu==40000 && mapped==5000 && direct==5000,
            "mixed workload did not reach 50000 requests");
    h.check(mask==0x1ffff && reads && writes && hits>=2000 && misses,
            "mixed traffic coverage missing");
    h.check(h.checked_frames-initial_frames>=8,"insufficient stress pixel frames");
    std::cout<<"Stress seed=65c02a11 CPU="<<cpu<<" mapped="<<mapped
             <<" direct="<<direct<<" reads="<<reads<<" writes="<<writes
             <<" CPU cache hits="<<hits<<" misses="<<misses
             <<" logical banks=0x"<<std::hex<<mask<<std::dec<<"\n";
}

// Staged CPU requests are interrupted on physical boundaries, rather
// than setting internal controller state or inventing a completion.
void stage_cpu(Harness& h,uint16_t address,bool read,uint8_t data,bool m1=false) {
    h.check(!h.p.cpu_clk && h.p.cpu_ready && !h.p.core_halted,"CPU stage not low/ready");
    h.p.core_addr=address; h.p.core_rw=read; h.p.core_wdata=data; h.p.core_m1=m1;
    h.p.eval();
    for(unsigned n=0;!h.p.cpu_rise_ce && n<PERIOD;++n) h.tick();
    h.check(h.p.cpu_rise_ce,"CPU rise missing for reset stimulus");
    h.memory.clear_transaction();
}

void reset_cpu(Harness& h) {
    h.begin_transactions();
    const Font font=load_font(h);
    auto screen=scenario("text80");
    cpu_pattern(h,screen); apple_mode(h,screen);
    settled(h,font,screen,"reset-initial");
    constexpr uint16_t addr=0x1800;
    h.wr(addr,0x61); h.wr(addr+1,0x62);
    h.rd(addr,false,1); h.rd(addr,true,1);
    h.wr(0xc003); h.wr(0xc005);
    // Idle reset: old MMU/IOU state must clear, memory must persist.
    h.reboot();
    h.rd(0xc013); h.rd(0xc014); h.rd(0xc01a);
    h.rd(addr,false,1); h.rd(addr,false,0);
    h.rd(addr,true,1); h.rd(addr,true,0); h.rd(addr+1);

    // Reset after staging but before the physical CPU rise.
    stage_cpu(h,addr,false,0x91);
    h.interrupted_write(addr,0x91,false);
    h.reboot(); h.rd(addr,false,1); h.rd(addr+1);

    // Reset during an actual cache miss after its SDRAM read command,
    // before CPU response. Both cache tags must be cold after reboot.
    stage_cpu(h,0x2400,true,0,true);
    h.tick();
    for(unsigned n=0;h.memory.cpu_reads.empty() && n<HALF;++n) h.tick();
    h.check(h.memory.cpu_reads.size()==1 && !h.p.core_done && h.p.cpu_clk,
            "failed to interrupt real in-flight cache read");
    h.reboot();
    h.rd(0x2400,true,1); h.rd(0x2400,true,0);

    // Reset after CPU rise but before the physical write is sampled.
    stage_cpu(h,addr,false,0x92); h.tick();
    h.interrupted_write(addr,0x92,false);
    h.reboot(); h.rd(addr,false,1);

    // Reset after the physical write, before CPU fall. A committed byte
    // must survive even if the transaction has not retired.
    stage_cpu(h,addr,false,0x93); h.tick();
    for(unsigned n=0;!h.memory.write_commands && n<HALF;++n) h.tick();
    h.check(h.p.cpu_clk && !h.p.cpu_fall_ce,"missed in-flight CPU write window");
    h.interrupted_write(addr,0x93,true);
    h.reboot();
    h.rd(addr,false,1); h.rd(addr,false,0);
    h.rd(addr,true,1); h.rd(addr,true,0); h.rd(addr+1);
    apple_mode(h,screen);
    settled(h,font,screen,"screen-retained-after-cpu-resets");
}

// Align the final SPI payload edge relative to the actual physical fall.
// The transport synchronizes pins before pulsing CONTROL; eight master
// clocks cover the accepted transport pipeline and remain well before
// the following physical fall at either supported clock. No internal
// QUEUED/ARMED state is read or forced.
void queue_dma_write(Harness& h,Dma& a,uint32_t addr,uint8_t value) {
    a.stage(addr,value);
    h.check(!h.p.cpu_clk && h.p.core_halted,"DMA queue setup not low/halted");
    a.spi.start(CONTROL,HALT|MEMORY|WRITE,6,14,0,true,false);
    const unsigned payload=unsigned(a.spi.last_payload_rise());
    a.spi.hold(true,false);
    const unsigned phase=(h.pins.clock_counter-h.last_fall)%PERIOD;
    const unsigned offset=(PERIOD+4-((phase+payload)%PERIOD))%PERIOD;
    a.spi.start(CONTROL,HALT|MEMORY|WRITE,6,14,offset,true,false);
    h.memory.clear_transaction();
    while(a.spi.elapsed()<a.spi.last_payload_rise()+8) h.tick();
    h.check(!h.p.cpu_clk && h.pins.clock_counter-h.last_fall<HALF,
            "DMA queued stimulus missed low phase");
    h.interrupted_write(addr,value,false);
}

void reset_dma(Harness& h) {
    h.begin_transactions();
    const Font font=load_font(h);
    auto screen=scenario("text40");
    cpu_pattern(h,screen); apple_mode(h,screen);
    settled(h,font,screen,"dma-reset-initial");
    constexpr uint16_t addr=0x1800;
    h.wr(addr,0x31); h.wr(addr+1,0x32);
    Dma a(h);
    // Interrupted command windows: accepted wire payload before next fall,
    // after the arming fall, after rise, and after physical WRITE.
    for(unsigned point=0;point<4;++point) {
        a.halt(MEMORY);
        const uint8_t value=uint8_t(0x80+point);
        queue_dma_write(h,a,addr,value);
        if(point>=1) {
            for(unsigned n=0;!h.p.cpu_fall_ce && n<PERIOD;++n) h.tick();
            h.check(h.p.cpu_fall_ce,"DMA arm fall missing"); h.tick();
        }
        if(point>=2) {
            for(unsigned n=0;!h.p.cpu_rise_ce && n<PERIOD;++n) h.tick();
            h.check(h.p.cpu_rise_ce,"DMA active rise missing"); h.tick();
        }
        if(point==3) {
            for(unsigned n=0;!h.memory.write_commands && n<HALF;++n) h.tick();
            h.check(h.p.cpu_clk && !h.p.cpu_fall_ce,"missed in-flight DMA write window");
        }
        h.interrupted_write(addr,value,point==3);
        // Cancel only host wire scheduling; DUT reset must clear actual
        // ownership, completion flags, staged command and cache state.
        a.spi.hold(true,false); a.mode=0;
        h.reboot();
        a.equal(a.status(),0,"DMA status retained across reset");
        a.equal(a.frame(DATA_OUT).data,0,"DMA data retained across reset");
        h.rd(addr,false,1); h.rd(addr,true,1); h.rd(addr+1);
        a.halt(MEMORY);
        a.direct(addr,true);
        a.direct(addr+2,false,uint8_t(point));
        a.resume();
    }

    // Reset with CS held low in the middle of a CONTROL frame. The
    // post-reset tail without an idle preamble must not replay it.
    a.halt(MEMORY); a.stage(addr,0xee);
    a.spi.start(CONTROL,HALT|MEMORY|WRITE,6,14,0,true,false);
    while(a.spi.elapsed()<a.spi.last_payload_rise()-12) h.tick();
    h.check(!h.p.spi_cs,"partial SPI reset not selected");
    a.spi.hold(false,true); a.mode=0;
    h.reboot();
    a.spi.start(CONTROL,HALT|MEMORY|WRITE,6,14,0,false,false);
    a.spi.finish();
    a.equal(a.status(),0,"reset-era partial SPI control replay");
    h.rd(addr);
    a.halt(MEMORY);
    // Fresh ownership after reset, followed by mapped PROM verification.
    a.direct(addr,true);
    a.direct(addr,false,0x95);
    a.target(0); a.rd(0xfffc); a.rd(0xfffd);
    a.resume();
    h.rd(addr,false,1); h.rd(addr,true,1); h.rd(addr+1);
    apple_mode(h,screen);
    settled(h,font,screen,"screen-retained-after-dma-resets");
}

#include "phase6c5.inc"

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
            else if (name == "cpu_banks")    harness.cpu_banks();
            else if (name == "dma_mapped")   dma_mapped(harness);
            else if (name == "dma_direct")   dma_direct(harness);
            else if (name == "dma_coherence") dma_coherence(harness);
            else if (name == "dma_peripherals") dma_peripherals(harness);
            else if (name == "video_text") video_text(harness);
            else if (name == "video_graphics") video_graphics(harness);
            else if (name == "video_live") video_live(harness);
            else if (name == "video_dma") video_dma(harness);
            else if (name == "video_aux_isolation") video_aux_isolation(harness);
            else if (name == "stress_mixed") stress_mixed(harness);
            else if (name == "reset_cpu") reset_cpu(harness);
            else if (name == "reset_dma") reset_dma(harness);
            else if (name == "boot_download" || name == "boot_truncated" ||
                     name == "boot_reset_retry") boot_integration::run(harness,name);
            else throw std::runtime_error("unknown integration case");
            harness.report(name);
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL integration " << name << ": " << e.what() << "\n";
        return 1;
    }
}
