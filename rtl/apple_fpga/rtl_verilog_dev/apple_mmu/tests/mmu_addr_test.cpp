#include "Vmmu_addr.h"
#include "verilated_cov.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

enum Select { RAM = 1, ROM = 2, IOSEL = 4, IOSTB = 8, IO = 16, BOOT = 32 };
static unsigned checks;

static void check(Vmmu_addr &d, uint32_t address, bool read,
                  uint32_t mapped, unsigned select, bool clock = true)
{
    d.CLK = d.PHI_0 = 0;
    d.ADDR = address;
    d.CPU_RW = read;
    for (unsigned phase = 0; phase < (clock ? 2u : 1u); ++phase)
    {
        d.CLK = d.PHI_0 = phase;
        d.eval();
        const unsigned actual = (!d.RAM_EN_N ? RAM : 0) |
            (!d.ROM_EN_N ? ROM : 0) | (!d.IOSEL_N ? IOSEL : 0) |
            (!d.IOSTB_N ? IOSTB : 0) | (!d.C0XX_N ? IO : 0) |
            (!d.BOOTLDR_N ? BOOT : 0);
        if (actual != select || d.MEM_ADDR_OUT != mapped ||
            d.SDRAM_N != !(select & (RAM | ROM)))
        {
            std::fprintf(stderr, "FAIL %06x %c phase %u: addr=%06x selects=%02x, expected %06x/%02x\n",
                address, read ? 'R' : 'W', phase, d.MEM_ADDR_OUT, actual, mapped, select);
            std::abort();
        }
        ++checks;
    }
    if (clock)
    {
        d.CLK = d.PHI_0 = 0;
        d.eval();
    }
}

static void reset(Vmmu_addr &d)
{
    d.CLK = d.PHI_0 = 0;
    d.ADDR = 0;
    d.CPU_RW = 1;
    d.EXP16_BANK = 1;
    d.EXP16_WRITE = d.EXP16_RAM = 0;
    d.SW_RAMRD = d.SW_RAMWR = d.SW_80STORE = d.SW_HIRES = 0;
    d.SW_PAGE2 = d.SW_ALTZP = d.SW_SLOTXROM = d.SW_SLOT3ROM = 0;
    d.SW_BANK_SEL = d.SW_BOOTLDR = 0;
    d.RESET = 0;
    d.eval();
    d.CLK = d.PHI_0 = 1;
    d.eval();
    d.CLK = d.PHI_0 = 0;
    d.RESET = 1;
    d.eval();
}

int main(int argc, char **argv)
{
    Vmmu_addr d;
    reset(d);
    // Every bank-zero address, without clocking slot selection during the scan.
    d.SW_SLOT3ROM = 1;
    for (unsigned a = 0; a < 65536; ++a)
        for (bool read : {false, true})
        {
            if (a < 0xc000) check(d, a, read, a, RAM, false);
            else if (a < 0xc100) check(d, a, read, a & 255, IO, false);
            else if (a < 0xc800)
                check(d, a, read, 0xe30000 + (((a >> 8) & 7) << 12) + (a & 255),
                      IOSEL | (read ? ROM : 0), false);
            else check(d, a, read, read ? 0xff0000 + a : a, read ? ROM : 0, false);
        }

    // Reference sections 2/3/5: every RAM byte crossed with all six banking
    // controls, in both directions, at the first and last extended bank.
    for (unsigned bank : {0u, 127u})
        for (unsigned mode = 0; mode < 64; ++mode)
        {
            d.SW_BANK_SEL = bank;
            d.SW_RAMRD = mode & 1;
            d.SW_RAMWR = (mode >> 1) & 1;
            d.SW_80STORE = (mode >> 2) & 1;
            d.SW_HIRES = (mode >> 3) & 1;
            d.SW_PAGE2 = (mode >> 4) & 1;
            d.SW_ALTZP = (mode >> 5) & 1;
            for (unsigned a = 0; a < 0xc000; ++a)
                for (bool read : {false, true})
                {
                    bool aux = read ? d.SW_RAMRD : d.SW_RAMWR;
                    if (a < 0x200) aux = d.SW_ALTZP;
                    else if (d.SW_80STORE && ((a >= 0x400 && a < 0x800) ||
                             (d.SW_HIRES && a >= 0x2000 && a < 0x4000))) aux = d.SW_PAGE2;
                    check(d, a, read, a + (aux ? (bank + 1) * 65536 : 0), RAM, false);
                }
        }

    // All extended banks and all RAMRD/RAMWR/80STORE/HIRES/PAGE2/ALTZP states.
    const std::array<unsigned, 24> addresses = {0, 0xff, 0x100, 0x1ff,
        0x200, 0x3ff, 0x400, 0x401, 0x7fe, 0x7ff, 0x800, 0xbff,
        0xc00, 0x1fff, 0x2000, 0x2001, 0x3ffe, 0x3fff, 0x4000,
        0x5fff, 0x6000, 0x9fff, 0xa000, 0xbfff};
    for (unsigned bank = 0; bank < 128; ++bank)
        for (unsigned mode = 0; mode < 64; ++mode)
        {
            d.SW_BANK_SEL = bank;
            d.SW_RAMRD = mode & 1;
            d.SW_RAMWR = (mode >> 1) & 1;
            d.SW_80STORE = (mode >> 2) & 1;
            d.SW_HIRES = (mode >> 3) & 1;
            d.SW_PAGE2 = (mode >> 4) & 1;
            d.SW_ALTZP = (mode >> 5) & 1;
            for (bool read : {false, true})
                for (unsigned a : addresses)
                {
                    bool aux = read ? d.SW_RAMRD : d.SW_RAMWR;
                    if (a <= 0x1ff) aux = d.SW_ALTZP;
                    if (d.SW_80STORE && ((a >= 0x400 && a <= 0x7ff) ||
                        (d.SW_HIRES && a >= 0x2000 && a <= 0x3fff))) aux = d.SW_PAGE2;
                    check(d, a, read, a + (aux ? (bank + 1) * 65536 : 0), RAM);
                }
        }

    // LC read and write enables are independent. Both D000 banks and the
    // shared E000-FFFF area follow ALTZP, not RAMRD/RAMWR or 80STORE.
    for (unsigned bank = 0; bank < 128; ++bank)
    for (unsigned mode = 0; mode < 32; ++mode)
    {
        d.EXP16_BANK = mode & 1;
        d.EXP16_RAM = (mode >> 1) & 1;
        d.EXP16_WRITE = (mode >> 2) & 1;
        d.SW_ALTZP = (mode >> 3) & 1;
        d.SW_BOOTLDR = (mode >> 4) & 1;
        d.SW_BANK_SEL = bank;
        for (bool read : {false, true})
            for (unsigned a : {0xd000, 0xd123, 0xdfff, 0xe000, 0xefff, 0xf000, 0xffff})
            {
                const bool ram = read ? d.EXP16_RAM : d.EXP16_WRITE;
                unsigned mapped = a, select = 0;
                if (ram)
                {
                    if (a < 0xe000 && !d.EXP16_BANK) mapped -= 0x1000;
                    if (d.SW_ALTZP) mapped += (unsigned(d.SW_BANK_SEL) + 1) * 65536;
                    select = RAM;
                }
                else if (read)
                {
                    mapped = d.SW_BOOTLDR ? (a & 0xfff) : (0xff0000 + a);
                    select = d.SW_BOOTLDR ? BOOT : ROM;
                }
                check(d, a, read, mapped, select);
            }
    }

    // Reference section 4: every LC/ROM byte with all bank/read/write/ALTZP/
    // boot states. Other RAM switches deliberately oppose ALTZP.
    for (unsigned bank : {0u, 127u})
        for (unsigned mode = 0; mode < 32; ++mode)
        {
            d.SW_BANK_SEL = bank;
            d.EXP16_BANK = mode & 1;
            d.EXP16_RAM = (mode >> 1) & 1;
            d.EXP16_WRITE = (mode >> 2) & 1;
            d.SW_ALTZP = (mode >> 3) & 1;
            d.SW_BOOTLDR = (mode >> 4) & 1;
            d.SW_RAMRD = d.SW_RAMWR = !d.SW_ALTZP;
            d.SW_80STORE = d.SW_HIRES = d.SW_PAGE2 = 1;
            for (unsigned a = 0xd000; a <= 0xffff; ++a)
                for (bool read : {false, true})
                {
                    const bool ram = read ? d.EXP16_RAM : d.EXP16_WRITE;
                    unsigned mapped = a, select = 0;
                    if (ram)
                    {
                        if (a < 0xe000 && !d.EXP16_BANK) mapped -= 0x1000;
                        if (d.SW_ALTZP) mapped += (unsigned(d.SW_BANK_SEL) + 1) * 65536;
                        select = RAM;
                    }
                    else if (read)
                    {
                        mapped = d.SW_BOOTLDR ? (a & 0xfff) : (0xff0000 + a);
                        select = d.SW_BOOTLDR ? BOOT : ROM;
                    }
                    check(d, a, read, mapped, select, false);
                }
        }

    reset(d);
    // Every slot has exactly 256 IOSEL bytes plus a 2K IOSTB window.
    d.SW_SLOT3ROM = 1;
    for (unsigned slot = 1; slot <= 7; ++slot)
    {
        for (unsigned offset = 0; offset < 256; ++offset)
            check(d, 0xc000 + slot * 256 + offset, true, 0xe30000 + slot * 4096 + offset, ROM | IOSEL);
        for (unsigned offset = 0; offset < 2047; ++offset)
            check(d, 0xc800 + offset, true, 0xe30800 + slot * 4096 + offset, ROM | IOSTB);
        check(d, 0xcfff, true, 0xffcfff, ROM);
        check(d, 0xc800, true, 0xffc800, ROM);
    }
    check(d, 0xc5ab, false, 0xe350ab, IOSEL);
    check(d, 0xc923, false, 0xe35923, IOSTB);
    check(d, 0xcfff, false, 0x00cfff, 0);
    check(d, 0xc923, true, 0xffc923, ROM);

    // INTCXROM overrides immediately, without replacing the saved external slot.
    check(d, 0xc201, true, 0xe32001, ROM | IOSEL);
    d.SW_SLOTXROM = 1;
    check(d, 0xc601, true, 0xffc601, ROM);
    check(d, 0xc601, false, 0xc601, 0);
    check(d, 0xc923, true, 0xffc923, ROM);
    d.SW_SLOTXROM = 0;
    check(d, 0xc923, true, 0xe32923, ROM | IOSTB);

    // Internal C3's C8 latch survives other slots and changes to SLOTC3ROM.
    d.SW_SLOT3ROM = 0;
    check(d, 0xc301, true, 0xffc301, ROM);
    check(d, 0xc601, true, 0xe36001, ROM | IOSEL);
    d.SW_SLOT3ROM = 1;
    check(d, 0xc923, true, 0xffc923, ROM);
    check(d, 0xcfff, true, 0xffcfff, ROM);
    check(d, 0xc601, true, 0xe36001, ROM | IOSEL);

    // All nonzero banks are writable storage, even C0xx/C3xx/CFFF/ROM aliases.
    // They must neither invoke I/O nor change the saved slot / internal C8 latch.
    d.SW_BOOTLDR = 1;
    d.SW_SLOT3ROM = 0;
    for (unsigned bank = 1; bank <= 255; ++bank)
        for (unsigned a : {0, 0x400, 0xc000, 0xc080, 0xc301, 0xc701, 0xc923, 0xcfff, 0xd000, 0xffff})
            for (bool read : {false, true})
                check(d, bank * 65536 + a, read, bank * 65536 + a, RAM);
    check(d, 0xc923, true, 0xe36923, ROM | IOSTB);
    check(d, 0xc301, true, 0x301, BOOT);
    check(d, 0xc923, true, 0x923, BOOT);
    check(d, 0xc923, false, 0xc923, 0);
    check(d, 0xfffc, true, 0xffc, BOOT);
    d.SW_BOOTLDR = 0;
    check(d, 0xfffc, true, 0xfffffc, ROM);
    d.RESET = 0;
    d.eval();
    d.RESET = 1;
    check(d, 0xc923, true, 0xffc923, ROM);

    // Cross every Cxxx byte with saved external owner, internal-C8 latch,
    // both ROM switches, boot override, and R/W. Observe without advancing
    // state, then test state changes separately in the connected-bus suite.
    for (unsigned owner = 0; owner <= 7; ++owner)
        for (bool internal_c8 : {false, true})
        {
            reset(d);
            d.SW_SLOT3ROM = 1;
            if (owner) check(d, 0xc000 + owner * 256, true, 0xe30000 + owner * 4096, ROM | IOSEL);
            if (internal_c8)
            {
                d.SW_SLOT3ROM = 0;
                check(d, 0xc300, true, 0xffc300, ROM);
            }
            for (unsigned mode = 0; mode < 8; ++mode)
            {
                d.SW_SLOTXROM = mode & 1;
                d.SW_SLOT3ROM = (mode >> 1) & 1;
                d.SW_BOOTLDR = (mode >> 2) & 1;
                for (unsigned a = 0xc000; a <= 0xcfff; ++a)
                    for (bool read : {false, true})
                    {
                        if (a < 0xc100) { check(d, a, read, a & 255, IO, false); continue; }
                        const unsigned slot = (a - 0xc000) / 256;
                        const bool internal = d.SW_SLOTXROM ||
                            (a < 0xc800 ? (slot == 3 && !d.SW_SLOT3ROM) :
                             (!owner || internal_c8 || a == 0xcfff));
                        if (internal)
                            check(d, a, read, read ? (d.SW_BOOTLDR ? (a & 0xfff) : 0xff0000 + a) : a,
                                  read ? (d.SW_BOOTLDR ? BOOT : ROM) : 0, false);
                        else
                            check(d, a, read, a < 0xc800 ? 0xe30000 + slot * 4096 + (a & 255) :
                                  0xe30800 + owner * 4096 + (a - 0xc800),
                                  (a < 0xc800 ? IOSEL : IOSTB) | (read ? ROM : 0), false);
                    }
            }
        }

    // Every byte in all 255 native banks, in both directions. Rotate all
    // controls across addresses to catch accidental bank-zero decode leakage.
    for (unsigned bank = 1; bank <= 255; ++bank)
        for (unsigned a = 0; a <= 0xffff; ++a)
        {
            const unsigned mode = a ^ (bank * 37);
            d.SW_RAMRD = mode & 1;
            d.SW_RAMWR = (mode >> 1) & 1;
            d.SW_80STORE = (mode >> 2) & 1;
            d.SW_HIRES = (mode >> 3) & 1;
            d.SW_PAGE2 = (mode >> 4) & 1;
            d.SW_ALTZP = (mode >> 5) & 1;
            d.SW_SLOTXROM = (mode >> 6) & 1;
            d.SW_SLOT3ROM = (mode >> 7) & 1;
            d.SW_BOOTLDR = (mode >> 8) & 1;
            d.EXP16_BANK = (mode >> 9) & 1;
            d.EXP16_WRITE = (mode >> 10) & 1;
            d.EXP16_RAM = (mode >> 11) & 1;
            d.SW_BANK_SEL = (mode >> 3) & 127;
            for (bool read : {false, true})
                check(d, bank * 65536 + a, read, bank * 65536 + a, RAM, false);
        }
    d.final();
    if (argc > 1) VerilatedCov::write(argv[1]);
    std::printf("PASS MMU: %u address/select observations; exhaustive RAM/LC/slot crosses and every native byte in both directions\n", checks);
}
