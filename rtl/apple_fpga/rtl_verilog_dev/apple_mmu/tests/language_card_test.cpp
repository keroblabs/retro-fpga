#include "Vsoftswitch.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>

static void access(Vsoftswitch &d, unsigned address, bool read, bool io = true, bool enable = true)
{
    d.clk = 0;
    d.cpu_addr = address;
    d.cpu_rw = read;
    d.mem_dev_io = io;
    d.cpu_phi = enable;
    d.eval();
    d.clk = 1;
    d.eval();
    d.clk = 0;
    d.eval();
}

int main()
{
    Vsoftswitch d;
    d.clk = d.reset_n = d.cpu_phi = d.mem_dev_io = d.v_blanking = d.cpu_din = 0;
    d.eval();
    access(d, 0, true, false);
    assert(!d.SW_LCRAM && d.SW_LCBNK2 && d.SW_LCWRT && !d.SW_LC_PREWRITE);
    d.reset_n = 1;
    for (unsigned first = 0x81; first <= 0x8f; first += 2)
        for (unsigned second = 0x81; second <= 0x8f; second += 2)
        {
            access(d, 0x82, true);
            assert(!d.SW_LCWRT && !d.SW_LC_PREWRITE);
            access(d, first, true);
            assert(!d.SW_LCWRT && d.SW_LC_PREWRITE);
            access(d, 0x80, false, false); // ordinary memory preserves prewrite
            access(d, 0x82, true, true, false); // no completed bus access
            assert(!d.SW_LCWRT && d.SW_LC_PREWRITE);
            access(d, second, true);
            assert(d.SW_LCWRT && d.SW_LC_PREWRITE);
            assert(d.SW_LCBNK2 == !(second & 8));
            assert(d.SW_LCRAM == ((second & 3) == 3));
            access(d, second, false);
            assert(d.SW_LCWRT && !d.SW_LC_PREWRITE);
        }
    for (unsigned a = 0x80; a <= 0x8f; ++a)
        for (bool read : {false, true})
        {
            access(d, a & ~1u, true);
            access(d, a, read);
            assert(d.SW_LCBNK2 == !(a & 8));
            assert(d.SW_LCRAM == ((a & 3) == 0 || (a & 3) == 3));
            assert(!d.SW_LCWRT);
            assert(d.SW_LC_PREWRITE == ((a & 1) && read));
        }
    access(d, 0x82, true);
    access(d, 0x81, true);
    access(d, 0x83, false); // odd write cancels arming without enabling writes
    access(d, 0x8f, true);
    assert(!d.SW_LCWRT && d.SW_LC_PREWRITE);
    access(d, 0x85, true);
    assert(d.SW_LCWRT);
    access(d, 0x80, false);
    assert(!d.SW_LCWRT && !d.SW_LC_PREWRITE);
    puts("PASS IIe language card: reset, all odd-address pairs/mirrors/banks, read modes, qualification, prewrite and odd-write retention");
}
