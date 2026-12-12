#include "Vmmu_system_tb.h"
#include "verilated_cov.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <set>
#include <utility>

enum { STORE, RD, WR, CX, ZP, C3, PAGE, HIRES, LCRAM, LCBANK2, LCWRITE,
       PREWRITE, BOOT, TEXT, MIXED, COL80, ALTCHAR };
enum { RAM = 1, ROM = 2, IOSEL = 4, IOSTB = 8, IO = 16, BOOTROM = 32 };

// Behavioral oracle uses address intervals and externally documented switches.
// It does not access any DUT internal signals or calculate expected values from
// DUT outputs. Project-specific slot fallback and boot behavior are explicit.
struct Reference {
    std::array<bool, 17> s{};
    unsigned owner = 0;
    bool internal_c8 = false;
    Reference() { s[LCBANK2] = s[LCWRITE] = s[BOOT] = s[TEXT] = true; }
    unsigned packed() const {
        unsigned result = 0;
        for (unsigned i = 0; i < s.size(); ++i) result |= unsigned(s[i]) << i;
        return result;
    }
    unsigned lc() const { return (packed() >> LCRAM) & 15; }
    void access(unsigned a, bool read) {
        if (a >= 0x10000) return;
        if (a >= 0xc000 && a <= 0xc0ff) {
            const unsigned low = a & 255;
            if (low <= 15 && !read) {
                const unsigned destinations[] = {STORE, RD, WR, CX, ZP, C3, COL80, ALTCHAR};
                s[destinations[low / 2]] = low & 1;
            }
            if (low == 0x4e || low == 0x4f) s[BOOT] = low & 1;
            if (low >= 0x50 && low <= 0x57) {
                const unsigned destinations[] = {TEXT, MIXED, PAGE, HIRES};
                s[destinations[(low - 0x50) / 2]] = low & 1;
            }
            if (low >= 0x80 && low <= 0x8f) {
                s[LCBANK2] = low < 0x88;
                const bool read_ram[] = {true, false, false, true};
                s[LCRAM] = read_ram[low % 4];
                if (!(low & 1)) s[LCWRITE] = s[PREWRITE] = false;
                else {
                    if (read && s[PREWRITE]) s[LCWRITE] = true;
                    s[PREWRITE] = read;
                }
            }
        }
        if (a == 0xcfff) { owner = 0; internal_c8 = false; }
        else if (a >= 0xc100 && a <= 0xc7ff) {
            const unsigned slot = (a - 0xc000) / 256;
            if (!s[CX] && (slot != 3 || s[C3])) owner = slot;
            if (slot == 3 && !s[C3]) internal_c8 = true;
        }
    }
    std::pair<unsigned, unsigned> map(unsigned a, bool read, unsigned tk) const {
        if (a >= 0x10000) return {a, RAM};
        auto ram = [&](unsigned backing, bool aux) {
            return std::make_pair(backing + (aux ? (tk + 1) * 65536 : 0), unsigned(RAM));
        };
        auto firmware = [&]() {
            return !read ? std::make_pair(a, 0u) :
                s[BOOT] ? std::make_pair(a & 0xfff, unsigned(BOOTROM)) :
                          std::make_pair(0xff0000 + a, unsigned(ROM));
        };
        if (a < 0x200) return ram(a, s[ZP]);
        if (a < 0xc000) {
            bool aux = s[read ? RD : WR];
            if (s[STORE] && ((a >= 0x400 && a < 0x800) ||
                (a >= 0x2000 && a < 0x4000 && s[HIRES]))) aux = s[PAGE];
            return ram(a, aux);
        }
        if (a < 0xc100) return {a & 255, IO};
        if (a < 0xc800) {
            unsigned slot = (a - 0xc000) / 256;
            if (s[CX] || (slot == 3 && !s[C3])) return firmware();
            return {0xe30000 + slot * 4096 + (a & 255), IOSEL | (read ? ROM : 0)};
        }
        if (a < 0xd000) {
            if (s[CX] || internal_c8 || !owner || a == 0xcfff) return firmware();
            return {0xe30800 + owner * 4096 + a - 0xc800, IOSTB | (read ? ROM : 0)};
        }
        if (s[read ? LCRAM : LCWRITE])
            return ram(a - (a < 0xe000 && !s[LCBANK2] ? 4096 : 0), s[ZP]);
        return firmware();
    }
    unsigned status(unsigned a, bool blank) const {
        const unsigned sources[] = {LCBANK2, LCRAM, RD, WR, CX, ZP, C3, STORE,
                                    0, TEXT, MIXED, PAGE, HIRES, ALTCHAR, COL80};
        return 128 * (a == 0xc019 ? !blank : s[sources[a - 0xc011]]);
    }
};

struct Test {
    Vmmu_system_tb d;
    Reference ref;
    uint64_t checks = 0, accesses = 0;
    std::set<unsigned> lc_states, lc_events;
    void verify() {
        const auto expected = ref.map(d.address, d.cpu_rw, d.tkworks);
        const bool legacy_status = d.address >= 0xc011 && d.address <= 0xc01f;
        const bool gpio_status = d.address >= 0xc060 && d.address <= 0xc06f;
        bool status = d.cpu_rw && (legacy_status || gpio_status || d.address == 0xc073);
        const unsigned byte = d.cpu_rw && legacy_status ? ref.status(d.address, d.v_blanking) : 0;
        if (d.mapped_address != expected.first || d.selected != expected.second ||
            d.switch_state != ref.packed() || d.status_selected != status || d.status_data != byte) {
            std::fprintf(stderr, "FAIL connected access %llu: %06x %c clk=%u mapped=%06x/%06x selects=%02x/%02x switches=%05x/%05x status=%u:%02x/%u:%02x\n",
                static_cast<unsigned long long>(accesses), d.address, d.cpu_rw ? 'R' : 'W',
                d.clk, d.mapped_address, expected.first, d.selected, expected.second,
                d.switch_state, ref.packed(), d.status_selected, d.status_data, status, byte);
            std::abort();
        }
        ++checks;
    }
    void reset() {
        d.clk = d.cpu_access = d.address = d.tkworks = d.v_blanking = 0;
        d.cpu_rw = 1;
        // Establish a real reset assertion edge, including the first test.
        d.reset_n = 1;
        d.eval();
        d.reset_n = 0;
        d.eval();
        ref = Reference{};
        verify(); // asynchronous reset, before a clock
        d.reset_n = 1;
        d.eval();
        verify();
        lc_states.insert(ref.lc());
    }
    void access(unsigned address, bool read = true, bool enable = true) {
        d.clk = 0;
        d.address = address;
        d.cpu_rw = read;
        d.cpu_access = enable;
        d.eval();
        verify(); // correct address and selects before the sampling edge
        const unsigned old_lc = ref.lc();
        if (enable) ref.access(address, read);
        if (enable && address >= 0xc080 && address <= 0xc08f)
            lc_events.insert(old_lc * 32 + (address - 0xc080) * 2 + !read);
        d.clk = 1;
        d.eval();
        verify();
        d.clk = 0;
        d.eval();
        verify();
        lc_states.insert(ref.lc());
        ++accesses;
    }
    void lc_probes() {
        for (unsigned a : {0xd000u, 0xdfffu, 0xe000u, 0xffffu})
            for (bool read : {false, true}) access(a, read);
        access(0xc011); access(0xc012);
    }
    void seed_lc(unsigned state) {
        reset();
        access(0xc04e);
        const unsigned base = (state & 2) ? 0xc080 : 0xc088;
        const unsigned odd = base + ((state & 1) ? 3 : 1);
        access(base + 2);
        if (state & 4) { access(odd); access(odd); if (!(state & 8)) access(odd, false); }
        else if (state & 8) access(odd);
        else access(base + ((state & 1) ? 0 : 2));
        if (ref.lc() != state) std::abort();
    }
};

int main(int argc, char **argv)
{
    Test t;
    t.reset();
    // This harness ties CPU write data to zero; BANK_SEL readback is zero.
    t.access(0xc073, false, false);
    t.access(0xc073, false);
    t.access(0xc073);
    t.access(0xc073, true, false);
    t.access(0x1c073);
    t.access(0xfffc); // boot overlay at reset, then actual C04E handover
    for (bool read : {false, true}) {
        t.access(0xc04e, read); t.access(0xfffc);
        t.access(0xc04f, read); t.access(0xfffc);
        t.access(0xc04e, read, false); t.access(0xfffc);
        t.access(0xffc04e, read); t.access(0xfffc);
    }
    // Reference sections 3/5: switch strobes -> live bank routing, all states.
    for (unsigned tk : {0u, 1u, 63u, 127u})
        for (unsigned mode = 0; mode < 64; ++mode) {
            t.reset(); t.d.tkworks = tk;
            const unsigned strobes[] = {0xc002, 0xc004, 0xc000, 0xc056, 0xc054, 0xc008};
            for (unsigned i = 0; i < 6; ++i) t.access(strobes[i] + ((mode >> i) & 1), false);
            // Every C00x read must preserve the selected state, including even
            // reads while a switch is on and odd reads while it is off.
            for (unsigned a = 0xc000; a <= 0xc00f; ++a) t.access(a);
            for (unsigned a : {0u, 0xffu, 0x100u, 0x1ffu, 0x200u, 0x3ffu, 0x400u, 0x7ffu,
                 0x800u, 0xbffu, 0xc00u, 0x1fffu, 0x2000u, 0x3fffu, 0x4000u, 0x5fffu,
                 0x6000u, 0xbfffu, 0xc000u, 0xc0ffu})
                for (bool read : {false, true}) t.access(a, read);
            for (unsigned a = 0xc011; a <= 0xc01f; ++a) t.access(a);
        }
    // Every reachable LC state x every LC event, then observe mappings/status.
    for (unsigned state = 0; state < 16; ++state)
        for (unsigned event = 0; event < 32; ++event) {
            t.seed_lc(state);
            t.access(0xc080 + event / 2, !(event & 1));
            t.lc_probes();
        }
    // C0xx reads cannot change the write-only C00x memory switches, and
    // disabled/nonzero-bank cycles cannot update any switch or slot latch.
    for (unsigned a = 0; a < 256; ++a)
        for (bool read : {false, true}) {
            t.access(0xc000 + a, read, false);
            t.access(0x01c000 + a, read);
            if (a <= 15) t.access(0xc000 + a, true);
        }
    // All saved owners and C8 states, both selectors and boot modes, all slot
    // and CFFF read/write transitions. Check the subsequent C8 mapping too.
    for (unsigned owner = 0; owner <= 7; ++owner)
        for (bool c8 : {false, true})
            for (unsigned mode = 0; mode < 8; ++mode)
                for (unsigned event = 0; event < 16; ++event) {
                    t.reset(); t.access(0xc00b, false);
                    if (owner) t.access(0xc000 + owner * 256);
                    if (c8) { t.access(0xc00a, false); t.access(0xc300); }
                    t.access(0xc006 + (mode & 1), false);
                    t.access(0xc00a + ((mode >> 1) & 1), false);
                    t.access(0xc04e + ((mode >> 2) & 1));
                    const unsigned a = event / 2 == 7 ? 0xcfff : 0xc100 + (event / 2) * 256;
                    t.access(a, !(event & 1));
                    t.access(0xc800); t.access(0xcffe);
                    t.access(0x01cfff); t.access(0xc923);
                    t.access(0xcfff); t.access(0xc923);
                }
    // Repeatable history mixing: long/native cycles, status, idle phases,
    // reset recovery, LC controls, slot transitions and boot handovers.
    std::mt19937 random(0x65816);
    for (unsigned i = 0; i < 100000; ++i) {
        if (i % 4096 == 0) t.reset();
        unsigned a = random();
        switch (i % 8) {
        case 0: a &= 0xffffff; break;
        case 1: a &= 0xffff; break;
        case 2: a = 0xc000 + (a & 255); break;
        case 3: a = 0xc080 + (a & 15); break;
        case 4: a = 0xc100 + a % 1792; break;
        case 5: a = 0xc800 + (a & 2047); break;
        case 6: a = (a & 1) ? 0xcfff : 0x01cfff; break;
        default: a = 0xc000 + a % 16; break;
        }
        t.d.tkworks = random() % 128;
        t.d.v_blanking = random() & 1;
        t.access(a, random() & 1, random() % 8 != 0);
    }
    if (t.lc_states.size() != 16 || t.lc_events.size() != 512) std::abort();
    t.d.final();
    if (argc > 1) VerilatedCov::write(argv[1]);
    std::printf("PASS connected MMU/softswitch: %llu accesses / %llu observations; LC states %zu/16, state/event bins %zu/512, all banking modes, slot/boot/status/native/idle sequences\n",
        static_cast<unsigned long long>(t.accesses), static_cast<unsigned long long>(t.checks),
        t.lc_states.size(), t.lc_events.size());
}
