#include "Vsoftswitch.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>

static void tick(Vsoftswitch &dut)
{
    dut.clk = 1;
    dut.eval();
    dut.clk = 0;
    dut.eval();
}

static void access(Vsoftswitch &dut, unsigned address, bool read,
                   bool io = true, bool enable = true, unsigned data = 0)
{
    dut.cpu_addr = address;
    dut.cpu_din = data;
    dut.cpu_rw = read;
    dut.mem_dev_io = io;
    dut.cpu_phi = enable;
    dut.eval();
    const bool selected = io && read &&
        ((address >= 0x11 && address <= 0x1f) ||
         (address >= 0x60 && address <= 0x6f) || address == 0x73);
    assert(dut.softsw_bus_cs == selected);
    if (!selected) assert(dut.cpu_dout == 0);
    const bool cassette = dut.cas_sig_out;
    const bool speaker = dut.speaker_out;
    tick(dut);
    assert(dut.cas_sig_out == (cassette ^
        (io && enable && address >= 0x20 && address <= 0x2f)));
    assert(dut.speaker_out == (speaker ^
        (io && enable && address >= 0x30 && address <= 0x3f)));
    dut.cpu_phi = 0;
    dut.eval();
}

static void gpio_inputs(Vsoftswitch &dut, unsigned value)
{
    dut.cas_sig_in = value & 1;
    dut.button_0_in = (value >> 1) & 1;
    dut.button_1_in = (value >> 2) & 1;
    dut.button_2_in = (value >> 3) & 1;
    dut.paddle_0_in = (value >> 4) & 1;
    dut.paddle_1_in = (value >> 5) & 1;
    dut.paddle_2_in = (value >> 6) & 1;
    dut.paddle_3_in = (value >> 7) & 1;
}

static unsigned video_state(const Vsoftswitch &dut)
{
    return dut.SW_AN0 | (dut.SW_AN1 << 1) | (dut.SW_AN2 << 2) |
           (dut.SW_DHIRES << 3) | (dut.SW_80COL << 4) |
           (dut.SW_TEXT << 5) | (dut.SW_HIRES << 6) |
           (dut.SW_MIXED << 7) | (dut.SW_PAGE2 << 8);
}

int main()
{
    Vsoftswitch dut;
    dut.clk = 0;
    dut.reset_n = 0;
    dut.cpu_addr = 0;
    dut.cpu_din = 0;
    dut.cpu_rw = 1;
    dut.cpu_phi = 0;
    dut.mem_dev_io = 0;
    dut.v_blanking = 0;
    gpio_inputs(dut, 0);
    dut.eval();
    tick(dut);
    assert(!dut.SW_DHIRES);
    assert((video_state(dut) & 7) == 7);
    assert(dut.SW_BOOTLDR);
    assert(dut.SW_BANK_SEL == 0);
    assert(!dut.cas_sig_out && !dut.speaker_out);
    dut.reset_n = 1;

    // Every cassette/speaker alias toggles on reads and writes, only once
    // per completed I/O access, and remains stable between CPU enables.
    for (unsigned address = 0x20; address <= 0x3f; ++address)
        for (bool read : {false, true})
        {
            access(dut, address, read, false);
            access(dut, address, read, true, false);
            access(dut, address, read);
            const bool cassette = dut.cas_sig_out;
            const bool speaker = dut.speaker_out;
            for (unsigned idle = 0; idle < 4; ++idle)
            {
                tick(dut);
                assert(dut.cas_sig_out == cassette);
                assert(dut.speaker_out == speaker);
            }
            access(dut, address, read);
        }

    // Exhaust all input combinations at both aliases. Readback is live,
    // independent of cpu_phi; writes and non-I/O accesses claim no read bus.
    for (unsigned inputs = 0; inputs < 256; ++inputs)
    {
        gpio_inputs(dut, inputs);
        for (unsigned address = 0x60; address <= 0x6f; ++address)
        {
            const unsigned expected = ((inputs >> (address & 7)) & 1) << 7;
            access(dut, address, true, true, false);
            assert(dut.cpu_dout == expected);
            access(dut, address, true);
            assert(dut.cpu_dout == expected);
            access(dut, address, false, true, true, 0xff);
            access(dut, address, true);
            assert(dut.cpu_dout == expected);
            access(dut, address, true, false);
        }
    }

    // Every CPU byte is truncated to seven bank bits; bit 7 reads as zero.
    for (unsigned data = 0; data < 256; ++data)
    {
        const auto before_video = video_state(dut);
        access(dut, 0x73, false, true, true, data);
        assert(dut.SW_BANK_SEL == (data & 0x7f));
        assert(video_state(dut) == before_video);
        assert(dut.SW_BOOTLDR);
        access(dut, 0x73, false, true, false, data ^ 0x7f);
        assert(dut.SW_BANK_SEL == (data & 0x7f));
        access(dut, 0x73, false, false, true, data ^ 0x7f);
        assert(dut.SW_BANK_SEL == (data & 0x7f));
        access(dut, 0x73, true, true, true, data ^ 0x7f);
        assert(dut.SW_BANK_SEL == (data & 0x7f));
        assert(dut.cpu_dout == (data & 0x7f));
        access(dut, 0x73, true, true, false);
        assert(dut.cpu_dout == (data & 0x7f));
        access(dut, 0x73, true, false);
        assert(dut.SW_BANK_SEL == (data & 0x7f));
    }

    // No other I/O offset aliases the bank register, on reads or writes.
    for (unsigned bank : {0u, 0x7fu})
    {
        access(dut, 0x73, false, true, true, bank);
        for (unsigned address = 0; address < 256; ++address)
            if (address != 0x73)
                for (bool read : {false, true})
                {
                    access(dut, address, read, true, true, bank ^ 0x7f);
                    assert(dut.SW_BANK_SEL == bank);
                }
    }

    // Boot overlay follows A0 on either read or write, only on completed I/O.
    for (unsigned address : {0x4eu, 0x4fu})
        for (bool read : {false, true})
        {
            access(dut, address ^ 1, true);
            const bool before = dut.SW_BOOTLDR;
            const auto before_video = video_state(dut);
            access(dut, address, read, false);
            assert(dut.SW_BOOTLDR == before);
            access(dut, address, read, true, false);
            assert(dut.SW_BOOTLDR == before);
            access(dut, address, read);
            assert(dut.SW_BOOTLDR == (address & 1));
            assert(video_state(dut) == before_video);
        }

    // No other C0xx address aliases either bootloader strobe.
    for (bool enabled : {false, true})
    {
        access(dut, enabled ? 0x4f : 0x4e, true);
        for (unsigned address = 0; address < 256; ++address)
            if (address != 0x4e && address != 0x4f)
                for (bool read : {false, true})
                {
                    access(dut, address, read);
                    assert(dut.SW_BOOTLDR == enabled);
                }
    }

    // Standard IIe double-hires setup works immediately, with no C07x write.
    access(dut, 0x0d, false);
    access(dut, 0x50, true);
    access(dut, 0x52, true);
    access(dut, 0x54, true);
    access(dut, 0x57, true);
    access(dut, 0x5e, true);
    assert(dut.SW_DHIRES && dut.SW_80COL && dut.SW_HIRES);
    assert(!dut.SW_TEXT && !dut.SW_MIXED && !dut.SW_PAGE2);

    // Each read/write strobe is gated by both the I/O decode and CPU enable.
    for (unsigned address = 0x58; address <= 0x5f; ++address)
        for (bool read : {false, true})
        {
            access(dut, address ^ 1, read);
            const auto before = video_state(dut);
            access(dut, address, read, false);
            assert(video_state(dut) == before);
            access(dut, address, read, true, false);
            assert(video_state(dut) == before);
            access(dut, address, read);
            const unsigned index = (address - 0x58) / 2;
            const unsigned mask = 1u << index;
            const bool expected = index == 3 ? !(address & 1) : (address & 1);
            assert(video_state(dut) == ((before & ~mask) | (expected ? mask : 0)));
        }

    // C07x accesses preserve video state; only C073 claims the read bus.
    for (bool enabled : {false, true})
    {
        access(dut, enabled ? 0x5e : 0x5f, true);
        for (unsigned address = 0x70; address <= 0x7f; ++address)
            for (bool read : {false, true})
            {
                const auto before = video_state(dut);
                access(dut, address, read);
                assert(video_state(dut) == before);
            }
    }

    // Former IOUDIS writes cannot inhibit any annunciator or DHIRES strobe.
    access(dut, 0x7e, false);
    for (unsigned address = 0x58; address <= 0x5f; ++address)
    {
        access(dut, address, true);
        const unsigned index = (address - 0x58) / 2;
        const bool expected = index == 3 ? !(address & 1) : (address & 1);
        assert(bool(video_state(dut) & (1u << index)) == expected);
    }

    // Check read-bus ownership across the entire low I/O page.
    for (unsigned address = 0; address < 256; ++address)
        for (bool read : {false, true})
            access(dut, address, read, true, false);

    access(dut, 0x5e, false);
    assert(dut.SW_DHIRES);
    access(dut, 0x4e, false);
    assert(!dut.SW_BOOTLDR);
    access(dut, 0x73, false, true, true, 0xff);
    assert(dut.SW_BANK_SEL == 0x7f);
    access(dut, 0x73, true);
    // Assert asynchronous reset while both toggle outputs are high.
    if (!dut.cas_sig_out) access(dut, 0x20, true);
    if (!dut.speaker_out) access(dut, 0x30, false);
    access(dut, 0x73, true);
    dut.reset_n = 0;
    dut.eval();
    assert(!dut.cas_sig_out && !dut.speaker_out);
    assert(!dut.SW_DHIRES);
    assert(dut.SW_BOOTLDR);
    assert(dut.SW_BANK_SEL == 0);
    assert(dut.cpu_dout == 0);
    dut.final();
    puts("PASS soft switches: cassette/speaker toggles and all aliases, all 256 GPIO input combinations and mirrors, bit-7 readback, CPU/I/O qualification, async reset; seven-bit C073 BANK_SEL, BOOTLDR, IIe DHIRES, AN0-AN2 and read-bus ownership");
}
