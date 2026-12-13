#include "Vapple_system_dma.h"
#include "verilated.h"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

constexpr unsigned GRANT      = 0x01;
constexpr unsigned BUSY       = 0x02;
constexpr unsigned READ_DONE  = 0x04;
constexpr unsigned ERROR      = 0x08;
constexpr unsigned MODE       = 0x10;
constexpr unsigned HALT_REQ   = 0x20;
constexpr unsigned WRITE_DONE = 0x40;
constexpr unsigned FAULT      = 0x80;
constexpr unsigned DONE_MASK = READ_DONE | WRITE_DONE;

constexpr unsigned HALT       = 0x01;
constexpr unsigned MEMORY     = 0x02;
constexpr unsigned INC        = 0x04;
constexpr unsigned CLR        = 0x08;
constexpr unsigned READ       = 0x10;
constexpr unsigned WRITE      = 0x20;

constexpr unsigned PERIOD = SYSTEM_CLOCK_HZ == 100700000 ? 96 : 48;
constexpr unsigned HALF = PERIOD / 2;

enum class Response { None, Write, Read, InvalidRead };

struct Test {
    Vapple_system_dma r;
    unsigned phase = 0;
    uint64_t ticks = 0;
    unsigned rises = 0, falls = 0;

    Test() { reset(); }

    void check(bool ok, const char* message) const {
        if (!ok)
            throw std::runtime_error(std::string(message) +
                " [tick=" + std::to_string(ticks) +
                ", phase=" + std::to_string(phase) +
                ", status=" + std::to_string(r.status) +
                ", addr=" + std::to_string(r.dma_addr) + "]");
    }

    // Continuous physical schedule: rise at phase zero, fall at HALF.
    // Record enables before the master edge, exactly as the consumers do.
    void tick(Response response = Response::None, uint8_t value = 0) {
        r.cpu_rise_ce = phase == 0;
        r.cpu_fall_ce = phase == HALF;
        r.dma_done = response != Response::None;
        r.dma_rdata_valid = response == Response::Read;
        r.dma_rdata = value;

        r.clk = 0;
        r.eval();

        if (r.reset_n) {
            check(!(r.dma_cpu_sel && r.dma_memory_sel), "both owners selected");
            check(!r.dma_m1, "DMA must be a data access");
            if (r.dma_cycle)
                check(r.bus_granted && r.cpu_halted, "cycle without ownership");
            if (r.dma_rise_ce)
                check(phase == 0 && r.dma_cycle, "invalid DMA rise");
            if (r.dma_fall_ce)
                check(phase == HALF && r.dma_cycle, "invalid DMA fall");
            rises += r.dma_rise_ce;
            falls += r.dma_fall_ce;
        }

        r.clk = 1;
        r.eval();
        r.clk = 0;
        r.eval();

        phase = (phase + 1) % PERIOD;
        ++ticks;
    }

    void reset() {
        r.reset_n = 0;
        r.control = 0;
        r.control_wr = 0;
        r.dma_addr_l = 0;
        r.dma_addr_h = 0;
        r.dma_addr_bank = 0;
        r.data_in = 0;
        r.cpu_halted = 0;
        r.cpu_ready = 1;
        r.boot_active = 1;
        tick();
        tick();
        r.reset_n = 1;
        tick();
        rises = falls = 0;
        check(r.status == 0 && r.data_out == 0 && r.dma_addr == 0 &&
              !r.halt_request && !r.bus_granted && !r.dma_cycle,
              "reset contract");
    }

    void idle(unsigned count) {
        while (count--)
            tick();
    }

    void at_phase(unsigned wanted) {
        for (unsigned n = 0; phase != wanted && n < PERIOD; ++n)
            tick();
        check(phase == wanted, "physical phase not reached");
    }

    // All staging is outside the DMA engine; only a control strobe commits.
    void stage(uint32_t address, uint8_t value = 0) {
        r.dma_addr_l = uint8_t(address);
        r.dma_addr_h = uint8_t(address >> 8);
        r.dma_addr_bank = uint8_t(address >> 16);
        r.data_in = value;
    }

    void control(unsigned value) {
        r.control = uint8_t(value);
        r.control_wr = 1;
        tick();
        r.control_wr = 0;
        r.eval();
    }

    void halt(unsigned mode) {
        control(HALT | mode);
        check(r.halt_request && !r.bus_granted, "halt must await CPU ack");
        idle(2 * PERIOD);
        check(!r.bus_granted && rises == 0, "grant before halt ack");

        at_phase(HALF + 1);
        r.cpu_halted = 1;
        at_phase(HALF);
        check(!r.bus_granted, "grant outside falling edge");
        tick();
        check(r.bus_granted && (r.status & GRANT), "grant not acquired");
        check(bool(r.dma_memory_sel) == bool(mode) &&
              bool(r.dma_cpu_sel) != bool(mode), "incorrect target");
    }

    void resume() {
        at_phase(HALF + 1);
        control(0);
        check(r.halt_request && r.bus_granted, "released before physical fall");
        at_phase(HALF);
        check(r.halt_request && r.bus_granted, "released in low/high interior");
        tick();
        check(!r.halt_request && !r.bus_granted, "grant not released");
        r.cpu_halted = 0;
        tick();
        check(!(r.status & FAULT), "normal resume faulted");
    }

    void accepted(unsigned command, uint32_t address, uint8_t value = 0) {
        control(command);
        check((r.status & (BUSY | DONE_MASK)) == BUSY, "command not queued");
        check(r.dma_addr == address, "captured address mismatch");
        check(bool(r.dma_rw) == bool(command & READ), "direction mismatch");
        check(r.dma_wdata == ((command & WRITE) ? value : 0), "captured data mismatch");
        check(!r.dma_cycle, "command armed before falling edge");
    }

    // Await the first real rise; reject duplicated or unscheduled requests.
    // An optional stale response on that edge must not be consumed.
    void begin(bool stale = false) {
        const unsigned old_rises = rises;
        const unsigned old_falls = falls;

        for (unsigned n = 0; rises == old_rises && n < 2 * PERIOD; ++n) {
            const bool rising = phase == 0 && r.dma_cycle;
            tick(stale && rising ? Response::Read : Response::None, 0xee);
        }

        check(rises == old_rises + 1 && falls == old_falls,
              "expected exactly one transaction rise");
        check(phase == 1 && r.dma_cycle, "not active after rise");
    }

    // Model a response anywhere after rise, including the final fall.
    // The expected result and timing are independent of DMA internals.
    void finish(bool read, uint8_t value = 0, unsigned delay = 2) {
        const unsigned old_rises = rises;
        const unsigned old_falls = falls;
        const uint32_t address = r.dma_addr;
        const uint8_t wdata = r.dma_wdata;

        check(phase == 1 && delay >= 1 && delay <= HALF, "invalid test schedule");
        for (unsigned p = 1; p <= HALF; ++p) {
            check(phase == p && r.dma_cycle && r.dma_addr == address &&
                  r.dma_wdata == wdata && bool(r.dma_rw) == read,
                  "request pins changed during high phase");
            check((r.status & (BUSY | DONE_MASK)) == BUSY,
                  "premature completion");
            Response response = Response::None;
            if (p == delay)
                response = read ? Response::Read : Response::Write;
            // Present poison on all other edges to detect uncaptured data.
            tick(response, p == delay ? value : uint8_t(value ^ 0xff));
        }

        check(rises == old_rises && falls == old_falls + 1,
              "not exactly one transaction fall");
        check(!(r.status & BUSY) && !r.dma_cycle &&
              (r.status & DONE_MASK) == (read ? READ_DONE : WRITE_DONE),
              "completion flags or retirement incorrect");
        check(r.dma_addr == address, "address advanced without next command");
        if (read)
            check(r.data_out == value, "read result mismatch");
    }

    void transfer(unsigned mode, uint32_t address, bool read,
                  uint8_t value, unsigned delay = 2) {
        stage(address, value);
        accepted(HALT | mode | (read ? READ : WRITE), address, value);
        begin();
        finish(read, value, delay);
    }

    void rejected(unsigned command) {
        const unsigned before = r.status;
        const auto address = r.dma_addr;
        const auto result = r.data_out;
        const auto data = r.dma_wdata;
        const auto rw = r.dma_rw;
        const unsigned count = rises;

        control(command);
        check(r.status == (before | ERROR) &&
              r.dma_addr == address && r.data_out == result &&
              r.dma_wdata == data && r.dma_rw == rw && rises == count,
              "rejected command changed accepted state");
    }

    void clear(unsigned mode) {
        const unsigned before = r.status;
        control(HALT | mode | CLR);
        check(r.status == (before & ~ERROR), "error clear changed status");
    }
};

void ownership(Test& t) {
    t.stage(0x400, 0x55);
    t.rejected(HALT | WRITE);
    t.control(CLR);
    t.check(t.r.status == 0, "clear while running");
    t.halt(0);
    t.rejected(WRITE);
    t.rejected(HALT | MEMORY | READ);
    t.clear(0);

    t.control(HALT | MEMORY);
    t.check(t.r.dma_memory_sel && !t.r.dma_cpu_sel, "direct mode selection");
    t.control(HALT);
    t.check(t.r.dma_cpu_sel && !t.r.dma_memory_sel, "mapped mode selection");
    t.idle(4 * PERIOD);
    t.check(t.rises == 0 && t.falls == 0, "idle DMA generated cycles");
    t.resume();
}

void transfers(Test& t) {
    t.halt(0);
    for (unsigned v = 0; v < 256; ++v) {
        t.transfer(0, 0xc000 + v, false, uint8_t(v));
        t.transfer(0, 0xc000 + v, true, uint8_t(v ^ 0xff), v % 2 ? HALF : 1);
    }

    t.control(HALT | MEMORY);
    for (unsigned bank = 0; bank < 17; ++bank) {
        t.transfer(MEMORY, (bank << 16) | 0x1234, false, uint8_t(bank));
        t.transfer(MEMORY, (bank << 16) | 0xfffe, true, uint8_t(0x70 + bank));
    }
    t.check(t.rises == 546 && t.falls == 546, "transfer count");
    t.check(!(t.r.status & ERROR), "unexpected command error");
}

void increment(Test& t) {
    t.halt(MEMORY);
    t.stage(0xfffe, 0x11);
    t.rejected(HALT | MEMORY | INC | WRITE);
    t.clear(MEMORY);
    t.transfer(MEMORY, 0xfffe, false, 0x11);

    for (unsigned i = 1; i <= 4; ++i) {
        // Staged address is intentionally unrelated to the continuation.
        t.stage(0xabcdef, uint8_t(i));
        t.accepted(HALT | MEMORY | INC | WRITE, 0xfffe + i, uint8_t(i));
        t.begin();
        t.finish(false);
    }

    t.accepted(HALT | MEMORY | INC | READ, 0x10003);
    t.begin();
    t.finish(true, 0x91);

    t.transfer(MEMORY, 0x10ffff, true, 0x95);
    t.rejected(HALT | MEMORY | INC | READ | CLR);
    t.check(t.r.data_out == 0x95, "boundary rejection lost result");
    t.clear(MEMORY);
    t.transfer(MEMORY, 0x400, true, 0x96);
    t.rejected(HALT | MEMORY | READ | WRITE);
    // Rejection preserves the last successful continuation.
    t.accepted(HALT | MEMORY | INC | READ | CLR, 0x401);
    t.begin();
    t.finish(true, 0x97);
    t.check(!(t.r.status & ERROR), "accepted CLR transfer");

    t.control(HALT);
    t.rejected(HALT | INC | READ);
    t.clear(0);
    t.transfer(0, 0xffff, false, 0xab);
    t.rejected(HALT | INC | WRITE);
    t.clear(0);
    t.transfer(0, 0x200, true, 0x66);
    t.resume();

    t.reset();
    t.halt(0);
    t.rejected(HALT | INC | READ);
    // Resume invalidates even without reset.
    t.clear(0);
    t.transfer(0, 0x200, true, 0x67);
    t.resume();
    t.control(HALT);
    t.r.cpu_halted = 1;
    t.at_phase(HALF);
    t.tick();
    t.rejected(HALT | INC | READ);
}

void interlocks(Test& t) {
    t.halt(MEMORY);
    t.transfer(MEMORY, 0x400, true, 0xa7);
    t.stage(0x12345, 0x88);
    t.r.cpu_ready = 0;
    t.accepted(HALT | MEMORY | WRITE, 0x12345, 0x88);
    const unsigned old_rises = t.rises;

    t.idle(2 * PERIOD);
    t.check(!t.r.dma_cycle && t.rises == old_rises, "started before ready");
    t.rejected(0);
    t.rejected(HALT | READ);
    t.rejected(HALT | MEMORY | WRITE | CLR);

    t.stage(0xffffff, 0x99);
    t.r.control = 0;
    t.idle(PERIOD);
    t.check(t.r.dma_addr == 0x12345 && t.r.dma_wdata == 0x88 &&
            t.r.halt_request && t.r.dma_memory_sel, "staging mutated request");

    t.r.cpu_ready = 1;
    t.begin(true);
    t.finish(false);
    t.check(t.r.data_out == 0xa7 && (t.r.status & ERROR), "write lost result/error");

    t.clear(MEMORY);
    t.stage(0x200);
    t.accepted(HALT | MEMORY | READ, 0x200);
    t.begin();
    // A completion without read-valid is insufficient. Follow it with a
    // genuine read before fall, without restarting the physical phase.
    t.tick(Response::InvalidRead, 0xee);
    t.check((t.r.status & (BUSY | DONE_MASK)) == BUSY, "invalid read completed");
    t.tick(Response::Read, 0x37);
    for (unsigned p = 3; p <= HALF; ++p) {
        t.check((t.r.status & (BUSY | DONE_MASK)) == BUSY, "early read completion");
        t.tick(Response::None, 0xcc);
    }
    t.check((t.r.status & (BUSY | DONE_MASK)) == READ_DONE &&
            t.r.data_out == 0x37, "read-valid capture or retention");
    t.rejected(HALT | MEMORY | 0x80);
    t.rejected(HALT | MEMORY | READ | WRITE | CLR);
    t.clear(MEMORY);
}

void protection(Test& t) {
    t.halt(MEMORY);
    t.r.boot_active = 0;
    t.stage(0x100000, 0x11);
    t.rejected(HALT | MEMORY | WRITE);
    t.clear(MEMORY);
    t.transfer(MEMORY, 0x10ffff, true, 0xfe);
    t.transfer(MEMORY, 0x0fffff, false, 0x22);
    t.rejected(HALT | MEMORY | INC | WRITE);
    t.clear(MEMORY);

    t.r.boot_active = 1;
    t.stage(0x100000, 0x33);
    t.accepted(HALT | MEMORY | WRITE, 0x100000, 0x33);
    t.r.boot_active = 0;
    t.idle(PERIOD);
    t.check((t.r.status & (ERROR | BUSY | DONE_MASK)) == ERROR &&
            !t.r.dma_cycle, "late ROM protection check");
    t.rejected(HALT | MEMORY | INC | READ);
    t.clear(MEMORY);

    t.r.boot_active = 1;
    t.transfer(MEMORY, 0x100000, false, 0x44);
    t.stage(0x110000);
    t.rejected(HALT | MEMORY | READ);
    t.clear(MEMORY);
    t.stage(0xffffff);
    t.rejected(HALT | MEMORY | WRITE);
    t.clear(MEMORY);

    t.control(HALT);
    t.stage(0x10000);
    t.rejected(HALT | READ);
    t.clear(0);
    t.transfer(0, 0xffff, true, 0x55);
}

void recovery(Test& t) {
    t.halt(0);
    t.stage(0x400, 0x41);
    t.accepted(HALT | WRITE, 0x400, 0x41);
    t.begin(true);
    t.idle(HALF);
    t.check((t.r.status & (FAULT | BUSY | ERROR | DONE_MASK)) ==
            (FAULT | BUSY | ERROR) && t.r.halt_request &&
            t.r.bus_granted && !t.r.dma_cycle, "missing completion not fatal");
    t.control(CLR);
    t.control(HALT | WRITE);
    t.idle(3 * PERIOD);
    t.check(t.r.halt_request && t.rises == 1 && (t.r.status & FAULT),
            "fault retried or resumed");

    // Reset in queued, armed, active and completed states.
    for (unsigned point = 0; point < 4; ++point) {
        t.reset();
        t.halt(MEMORY);
        t.stage(0x200);
        t.accepted(HALT | MEMORY | READ, 0x200);
        if (point == 1) {
            t.at_phase(HALF);
            t.tick();
            t.check(t.r.dma_cycle, "reset test did not arm");
        } else if (point >= 2) {
            t.begin();
            if (point == 3)
                t.finish(true, 0x89);
        }
        t.reset();
        t.idle(2 * PERIOD);
        t.check(t.r.status == 0 && t.rises == 0 && t.falls == 0,
                "reset replayed transaction");
    }

    t.halt(MEMORY);
    t.transfer(MEMORY, 0x200, true, 0x89);
    t.r.cpu_halted = 0;
    t.tick();
    t.check((t.r.status & (FAULT | ERROR)) == (FAULT | ERROR) &&
            t.r.halt_request && t.r.bus_granted, "lost halt ack not fatal");
}

void strobes(Test& t) {
    t.halt(0);
    t.stage(0x400, 0x41);
    t.r.control = HALT | WRITE;
    t.idle(3 * PERIOD);
    t.check(t.rises == 0 && !(t.r.status & (BUSY | DONE_MASK)),
            "control level executed without strobe");

    for (unsigned i = 0; i < 4; ++i) {
        t.accepted(HALT | WRITE, 0x400, 0x41);
        t.begin();
        t.finish(false);
        t.idle(2 * PERIOD);
        t.check(t.rises == i + 1 && t.falls == i + 1 &&
                (t.r.status & DONE_MASK) == WRITE_DONE,
                "persistent write control replayed");
    }

    for (unsigned i = 0; i < 4; ++i) {
        t.accepted(HALT | READ, 0x400);
        t.begin();
        t.finish(true, uint8_t(0x70 + i));
        for (unsigned n = 0; n < 2 * PERIOD; ++n) {
            t.check(t.r.data_out == 0x70 + i &&
                    (t.r.status & DONE_MASK) == READ_DONE, "read not retained");
            t.tick();
        }
        t.check(t.rises == i + 5 && t.falls == i + 5,
                "persistent read control replayed");
    }

    t.control(HALT | CLR);
    t.check(t.r.data_out == 0x73 && (t.r.status & DONE_MASK) == READ_DONE,
            "control-only command consumed read result");
    t.resume();
    t.check(t.r.data_out == 0x73 && (t.r.status & DONE_MASK) == READ_DONE,
            "resume consumed read result");
}

void phase_alignment(Test& t) {
    t.halt(0);
    // Commit one command at every possible master-clock offset, in each
    // target mode. Sweep the response through every high-phase position.
    for (unsigned mode : {0u, MEMORY}) {
        t.control(HALT | mode);
        for (unsigned p = 0; p < PERIOD; ++p) {
            t.at_phase(p);
            const uint32_t address = 0x400 + p;
            const bool read = p % 2 == 0;
            const uint8_t value = uint8_t(p ^ 0xa5);
            t.stage(address, value);
            t.accepted(HALT | mode | (read ? READ : WRITE), address, value);
            // The first arm must be on the next fall strictly AFTER commit.
            const unsigned until_fall = (HALF + PERIOD - p) % PERIOD;
            const unsigned wait = until_fall ? until_fall : PERIOD;
            for (unsigned i = 1; i < wait; ++i) {
                t.check(!t.r.dma_cycle, "armed outside first eligible fall");
                t.tick();
            }
            t.check(t.phase == HALF && !t.r.dma_cycle, "arm boundary");
            t.tick();
            t.check(t.r.dma_cycle && t.r.dma_addr == address, "not armed at fall");
            t.begin();
            t.finish(read, value, (p % HALF) + 1);
        }
    }
    t.check(t.rises == 2 * PERIOD && t.falls == 2 * PERIOD &&
            !(t.r.status & ERROR), "phase sweep transaction count");
}

} // namespace

int main(int argc, char** argv) {
    Verilated::commandArgs(argc, argv);
    Verilated::threadContextp()->threads(1);
    const std::string name = argc == 2 ? argv[1] : "";

    try {
        Test t;
        if      (name == "ownership")       ownership(t);
        else if (name == "transfers")       transfers(t);
        else if (name == "increment")       increment(t);
        else if (name == "interlocks")      interlocks(t);
        else if (name == "protection")      protection(t);
        else if (name == "recovery")        recovery(t);
        else if (name == "strobes")         strobes(t);
        else if (name == "phase_alignment") phase_alignment(t);
        else throw std::runtime_error("unknown DMA test");

        std::cout << "PASS DMA " << name << " " << SYSTEM_CLOCK_HZ
                  << " Hz, " << t.rises << " rises, " << t.falls
                  << " falls\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL DMA " << name << ": " << e.what() << "\n";
        return 1;
    }
}
