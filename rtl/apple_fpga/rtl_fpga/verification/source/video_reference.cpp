#include "video_reference.h"

namespace video {
// Every scenario fills all visible cells in both banks, not just a few probes.
// Region 2 also exercises mem_instance independently of the CPU's byte address.
const Scenario scenarios[] = {
    {"text40",           Mode::Text,  false,false,false,false,false,false,0},
    {"text40_page2",     Mode::Text,  false,false,true, false,false,false,0},
    {"text80",           Mode::Text,  true, false,false,false,false,true, 0},
    {"text80_alt_page2", Mode::Text,  true, false,true, true, false,true, 0},
    {"text80_region2",   Mode::Text,  true, false,false,false,false,true, 2},
    {"lores",            Mode::Lores, false,false,false,false,false,false,0},
    {"double_lores",     Mode::Lores, true, true, true, false,false,true, 0},
    {"hires_mono",       Mode::Hires, false,false,false,false,false,false,0},
    {"hires_color",      Mode::Hires, false,true, true, false,false,false,0},
    {"dhires_mono",      Mode::Hires, true, false,false,false,false,true, 0},
    {"dhires_color",     Mode::Hires, true, true, false,false,false,true, 0},
    {"mixed40",          Mode::Hires, false,true, false,false,true, false,0},
    {"mixed80",          Mode::Hires, true, true, true, true, true, true, 0},
};
const unsigned scenario_count = sizeof(scenarios)/sizeof(scenarios[0]);

uint32_t address(const Scenario& s, bool hires, unsigned line, unsigned col, bool aux)
{
    // Apple screen holes: three 64-line groups, eight 8-line bands.
    // For text/LORES, the caller passes the first scanline of a character row.
    const unsigned row = line / 8;
    const unsigned offset = (row % 8)*128 + (row / 8)*40 + col;
    const unsigned base = hires ? (s.page2 ? 0x4000 : 0x2000)
                                : (s.page2 ? 0x0800 : 0x0400);
    return (s.region << 20) + (aux ? 0x10000 : 0) + base + offset
         + (hires ? (line % 8)*1024 : 0);
}

uint8_t text_byte(const Scenario& s, unsigned row, unsigned col, bool aux)
{
    // High-bit-set normal glyphs, including the alternate-ROM upper half.
    // Distinct rows, columns, pages and bank lanes make ordering errors visible.
    return uint8_t(0xA0 + (row*13 + col*7 + (aux ? 29 : 0)
                        + (s.page2 ? 17 : 0) + s.region*5)%96);
}
uint8_t lores_byte(const Scenario& s, unsigned row, unsigned col, bool aux)
{
    unsigned lo = (col + row*3 + (aux ? 5 : 0) + (s.page2 ? 2 : 0)) % 16;
    unsigned hi = (col*3 + row + (aux ? 9 : 0) + (s.page2 ? 7 : 0)) % 16;
    return uint8_t(lo | (hi << 4));
}
uint8_t hires_byte(const Scenario& s, unsigned line, unsigned col, bool aux)
{
    // Deterministic non-symmetric seven-bit patterns; exercise isolated
    // pixels, runs, both bit-7 palettes and crossings between adjacent bytes.
    unsigned v = (line*11 + col*29 + (aux ? 53 : 0) + (s.page2 ? 19 : 0))
               ^ (0x55 >> ((line+col)%3));
    return uint8_t((v & 127) | (((col+line+unsigned(aux)+unsigned(s.page2))%2)*128));
}

uint16_t rgb565(uint16_t rgb)
{
    // Match the observer's zero-filled RGB444 -> RGB565 channel expansion.
    return uint16_t(((rgb & 0xf00)<<4) | ((rgb & 0x0f0)<<3) | ((rgb & 0x00f)<<1));
}

static constexpr uint16_t lores_palette[16] = {
    0x000,0x805,0x30d,0xc1f,0x061,0x777,0x18f,0xa9f,
    0x440,0xe50,0xbbb,0xf7d,0x1c0,0xcc1,0x4f8,0xfff
};
static constexpr uint16_t artifact_palette[16] = {
    0x000,0x906,0x22e,0xc3f,0x080,0x888,0x09f,0xaaf,
    0x640,0xf50,0x888,0xf8e,0x1d0,0xdd0,0x7fd,0xfff
};

static bool hgr_bit(const Scenario& s, unsigned line, int x)
{
    if (x < 0 || x >= 280) return false;
    return (hires_byte(s,line,unsigned(x)/7,false) >> (unsigned(x)%7)) & 1;
}
static bool dhgr_bit(const Scenario& s, unsigned line, unsigned x)
{
    if (x >= 560) return false;
    unsigned cell = x/7;
    return (hires_byte(s,line,cell/2,(cell%2)==0) >> (x%7)) & 1;
}

uint16_t pixel(const Scenario& s, const Font& font, unsigned x, unsigned y)
{
    if (x < left || x >= left+image_width || y < top || y >= top+image_height)
        return 0;
    x -= left;
    const unsigned line = (y-top)/2;
    const bool mixed_text = s.mixed && line >= 160;
    const bool text = s.mode == Mode::Text || mixed_text;
    if (text) {
        const bool wide = s.text80;
        const unsigned cell = x/(wide ? 7 : 14);
        const unsigned bit = (x/(wide ? 1 : 2))%7;
        const uint8_t ch = text_byte(s,line/8,wide ? cell/2 : cell,wide && cell%2==0);
        // This suite checks stable, normal glyphs before the flash divider
        // reaches its first transition; alternate character bank is separate.
        const unsigned index = (s.alternate ? 2048 : 0) + 1024 + (ch & 127)*8 + line%8;
        return rgb565((font[index] & (1u<<bit)) ? 0xfff : 0x000);
    }
    if (s.mode == Mode::Lores) {
        const unsigned cell = x/(s.wide ? 7 : 14);
        uint8_t ch = lores_byte(s,line/8,s.wide ? cell/2 : cell,s.wide && cell%2==0);
        unsigned index = (line%8 < 4 ? ch : ch>>4) & 15;
        return rgb565(lores_palette[index]);
    }
    if (!s.wide) {
        const int dot = int(x/2);
        if (!hgr_bit(s,line,dot)) return 0;
        if (!s.color || hgr_bit(s,line,dot-1) || hgr_bit(s,line,dot+1))
            return rgb565(0xfff);
        const bool high = (hires_byte(s,line,unsigned(dot)/7,false)&128)!=0;
        unsigned index = high ? ((dot%2) ? 9 : 6) : ((dot%2) ? 12 : 3);
        return rgb565(artifact_palette[index]);
    }
    if (!s.color) return rgb565(dhgr_bit(s,line,x) ? 0xfff : 0);
    // Documented digital DHGR colour contract: four consecutive serial
    // samples, phase relative to the left edge of the Apple image. Derive
    // from the logical byte stream, never from RTL FIFO words or counters.
    unsigned window = 0;
    for (unsigned n=0;n<4;++n) window = (window<<1)|unsigned(dhgr_bit(s,line,x+n));
    const unsigned phase = x%4;
    const unsigned p = ((window>>phase)|(window<<(4-phase))) & 15;
    const unsigned index = ((p&2)<<2)|(p&4)|((p&8)>>2)|(p&1);
    return rgb565(artifact_palette[index]);
}
}
