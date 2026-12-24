#include "video_reference.h"
#include <cstdio>
#include <stdexcept>

namespace video {
// Every scenario fills all visible cells in both banks, not just a few probes.
const Scenario scenarios[] = {
    {"text40",           Mode::Text,  false,false,false,false,false,false},
    {"text40_page2",     Mode::Text,  false,false,true, false,false,false},
    {"text80",           Mode::Text,  true, false,false,false,false,true},
    {"text80_alt_page2", Mode::Text,  true, false,true, true, false,true},
    {"lores",            Mode::Lores, false,false,false,false,false,false},
    {"double_lores",     Mode::Lores, true, true, true, false,false,true},
    {"hires_mono",       Mode::Hires, false,false,false,false,false,false},
    {"hires_color",      Mode::Hires, false,true, true, false,false,false},
    {"dhires_mono",      Mode::Hires, true, false,false,false,false,true},
    {"dhires_color",     Mode::Hires, true, true, false,false,false,true},
    {"mixed40",          Mode::Hires, false,true, false,false,true, false},
    {"mixed80",          Mode::Hires, true, true, true, true, true, true},
    {"glyph40_alt",      Mode::Text, false,false,false,true, false,false, Pattern::AllGlyphs},
    {"glyph80",          Mode::Text, true, false,true, false,false,true, Pattern::AllGlyphs},
    {"flash40",          Mode::Text, false,false,false,false,false,false, Pattern::AllGlyphs,true},
    {"flash80_alt",      Mode::Text, true, false,true, true, false,true, Pattern::AllGlyphs,true},
    {"hires_vectors",    Mode::Hires,false,true, false,false,false,false, Pattern::HgrVectors},
    {"dhires_vectors",   Mode::Hires,true, true, true, false,false,true, Pattern::DhgrVectors},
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
    return (aux ? 0x10000 : 0) + base + offset
         + (hires ? (line % 8)*1024 : 0);
}

uint8_t text_byte(const Scenario& s, unsigned row, unsigned col, bool aux)
{
    if (s.pattern == Pattern::AllGlyphs)
        return uint8_t(row*40 + col + (aux ? 101 : 0));
    if (row + s.scroll_rows >= 24) return 0xA0;
    const unsigned original_row = row;
    row += s.scroll_rows;
    // High-bit-set normal glyphs, including the alternate-ROM upper half.
    // Distinct rows, columns, pages and bank lanes make ordering errors visible.
    uint8_t ch = uint8_t(0xA0 + (row*13 + col*7 + (aux ? 29 : 0)
                        + (s.page2 ? 17 : 0))%96);
    if ((original_row==3 && (s.edits&1)) || (original_row==20 && (s.edits&2)))
        ch ^= 0x1f;
    return ch;
}
uint8_t lores_byte(const Scenario& s, unsigned row, unsigned col, bool aux)
{
    unsigned lo = (col + row*3 + (aux ? 5 : 0) + (s.page2 ? 2 : 0)) % 16;
    unsigned hi = (col*3 + row + (aux ? 9 : 0) + (s.page2 ? 7 : 0)) % 16;
    return uint8_t(lo | (hi << 4));
}
uint8_t hires_byte(const Scenario& s, unsigned line, unsigned col, bool aux)
{
    if (s.pattern == Pattern::HgrVectors && !aux) {
        // 128 combinations: prev2/prev/current/next/next2, native parity and
        // byte bit 7. Place the 5-bit windows at every 7-dot boundary
        // (including every 14-dot packed-word boundary), plus full-line solid
        // fills (128..131) and line-edge probes (132..191).
        if (line >= 128 && line < 132) {
            const unsigned high = ((line - 128) >> 1) & 1;
            const unsigned odd_fill = (line - 128) & 1;
            const unsigned even_col_bits = odd_fill ? 0x2a : 0x55;
            const unsigned odd_col_bits  = odd_fill ? 0x55 : 0x2a;
            return uint8_t((high << 7) | ((col & 1) ? odd_col_bits : even_col_bits));
        }
        const unsigned vector = line % 128;
        const unsigned parity = (vector >> 5) & 1;
        const unsigned high = (vector >> 6) & 1;
        unsigned data = high << 7;
        for (unsigned bit = 0; bit < 7; ++bit) {
            const int x = int(col*7+bit);
            bool on = false;
            if (line < 128) {
                for (int boundary=7; boundary<280; boundary+=7) {
                    int centre = boundary-1;
                    if (unsigned(centre%2)!=parity) ++centre;
                    if (x>=centre-2 && x<=centre+2)
                        on |= (vector >> (x-centre+2)) & 1;
                }
            } else {
                // Edges have no neighbours outside the visible source line.
                if (x <= 2) on = (vector >> (x + 2)) & 1;
                if (x >= 277) on = (vector >> (279 - x + 2)) & 1;
            }
            if (on) data |= 1u<<bit;
        }
        return uint8_t(data);
    }
    if (s.pattern == Pattern::DhgrVectors && line < 64) {
        // All 16 repeating four-bit carriers, four repetitions per line
        // group. LSB-first packing into successive AUX/MAIN seven-bit bytes.
        // Bit 7 varies but must never affect DHGR colour.
        const unsigned carrier = line % 16;
        const unsigned start = (col*2 + (aux ? 0 : 1))*7;
        unsigned data = ((col+line+unsigned(aux))%2)*128;
        for (unsigned bit=0; bit<7; ++bit)
            data |= ((carrier >> (3-(start+bit)%4)) & 1) << bit;
        return uint8_t(data);
    }
    // Deterministic non-symmetric seven-bit patterns; exercise isolated
    // pixels, runs, both bit-7 palettes and crossings between adjacent bytes.
    unsigned v = (line*11 + col*29 + (aux ? 53 : 0) + (s.page2 ? 19 : 0))
               ^ (0x55 >> ((line+col)%3));
    uint8_t value = uint8_t((v & 127) | (((col+line+unsigned(aux)+unsigned(s.page2))%2)*128));
    if ((line==24 && (s.edits&1)) || (line==160 && (s.edits&2)))
        value ^= 0xff;
    return value;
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

uint16_t pixel(const Scenario& s, const Font& font, unsigned x, unsigned y, bool flash)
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
        // Apple IIe character classes, expressed as ROM bank selection.
        // $00-$3F inverse, $40-$7F flashing only with ALTCHAR off,
        // $80-$FF normal. ALTCHAR selects a fixed special/inverse glyph
        // for $40-$7F; normal characters never change with flash phase.
        unsigned glyph_bank;
        if (ch >= 0x80) glyph_bank = ch >= 0xc0 ? 3 : 2;
        else if (ch < 0x40) glyph_bank = 0;
        else if (s.alternate) glyph_bank = 1;
        else glyph_bank = flash ? 2 : 0;
        const unsigned index = (s.alternate ? 2048 : 0) + glyph_bank*512
                             + (ch & 63)*8 + line%8;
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
        const bool curr = hgr_bit(s,line,dot);
        if (!s.color) return rgb565(curr ? 0xfff : 0);
        const bool prev = hgr_bit(s,line,dot-1);
        const bool next = hgr_bit(s,line,dot+1);
        const bool high = (hires_byte(s,line,unsigned(dot)/7,false)&128)!=0;
        if (curr) {
            if (prev || next) return rgb565(0xfff);
            unsigned index = high ? ((dot%2) ? 9 : 6) : ((dot%2) ? 12 : 3);
            return rgb565(artifact_palette[index]);
        }
        if (prev && next && !(hgr_bit(s,line,dot-2) && hgr_bit(s,line,dot+2))) {
            unsigned index = high ? ((dot%2) ? 6 : 9) : ((dot%2) ? 3 : 12);
            return rgb565(artifact_palette[index]);
        }
        return 0;
    }
    if (!s.color) return rgb565(dhgr_bit(s,line,x) ? 0xfff : 0);
    // Documented digital DHGR colour contract: four consecutive serial
    // samples, phase relative to the left edge of the Apple image. Derive
    // from the logical byte stream, never from RTL FIFO words or counters.
    unsigned window = 0;
    for (unsigned n=0;n<4;++n) window = (window<<1)|unsigned(dhgr_bit(s,line,x+n));
    // Independently specified solid-fill table from the digital design
    // contract. The last three pixels use zero-padded lookahead instead.
    // In particular 08/11/22/44 is deep red, 11/22/44/08 dark blue.
    if (s.pattern == Pattern::DhgrVectors && line<64 && x<557) {
        static constexpr uint16_t solid[16] = {
            0x000,0x906,0x640,0xf50,0x080,0x888,0x1d0,0xdd0,
            0x22e,0xc3f,0x888,0xf8e,0x09f,0xaaf,0x7fd,0xfff
        };
        return rgb565(solid[line%16]);
    }
    const unsigned phase = x%4;
    const unsigned p = ((window>>phase)|(window<<(4-phase))) & 15;
    const unsigned index = ((p&2)<<2)|(p&4)|((p&8)>>2)|(p&1);
    return rgb565(artifact_palette[index]);
}

void verify_vector_coverage(const Scenario& s)
{
    if (s.pattern == Pattern::AllGlyphs) {
        bool seen[2][256] = {};
        for (unsigned row=0;row<24;++row)
            for (unsigned col=0;col<40;++col)
                for (unsigned bank=0;bank<2;++bank)
                    seen[bank][text_byte(s,row,col,bank!=0)] = true;
        for (unsigned bank=0;bank<(s.text80?2u:1u);++bank)
            for (bool hit:seen[bank])
                if (!hit) throw std::runtime_error("missing visible character code");
        std::printf("Coverage: all 256 character codes in each displayed bank, all 8 glyph rows\n");
    }
    if (s.pattern == Pattern::HgrVectors) {
        uint64_t all[2]={}, byte_edges[2]={}, word_edges[2]={};
        for (unsigned line=0;line<192;++line)
            for (int x=0;x<280;++x) {
                const unsigned flags = unsigned(hgr_bit(s,line,x-2))
                    | (unsigned(hgr_bit(s,line,x-1))<<1)
                    | (unsigned(hgr_bit(s,line,x))<<2)
                    | (unsigned(hgr_bit(s,line,x+1))<<3)
                    | (unsigned(hgr_bit(s,line,x+2))<<4)
                    | (unsigned(x%2)<<5)
                    | (unsigned(hires_byte(s,line,unsigned(x)/7,false)>>7)<<6);
                const unsigned bank = flags >> 6;
                const uint64_t bit = uint64_t(1)<<(flags & 63);
                all[bank] |= bit;
                if (x%7==0 || x%7==6) byte_edges[bank] |= bit;
                if (x%14==0 || x%14==13) word_edges[bank] |= bit;
            }
        if (all[0]!=~uint64_t(0) || all[1]!=~uint64_t(0) ||
            byte_edges[0]!=~uint64_t(0) || byte_edges[1]!=~uint64_t(0) ||
            word_edges[0]!=~uint64_t(0) || word_edges[1]!=~uint64_t(0))
            throw std::runtime_error("missing 5-bit HGR neighbourhood/phase vector coverage");
        std::printf("Coverage: 128/128 HGR 5-bit vectors, 128/128 at byte edges, 128/128 at packed-word edges\n");
    }
    if (s.pattern == Pattern::DhgrVectors) {
        unsigned all[4]={}, byte_edges[4]={}, word_edges[4]={};
        for (unsigned line=0;line<192;++line)
            for (unsigned x=0;x<557;++x) {
                unsigned window=0;
                for (unsigned n=0;n<4;++n)
                    window=(window<<1)|unsigned(dhgr_bit(s,line,x+n));
                const unsigned phase=x%4, mask=1u<<window;
                all[phase] |= mask;
                if (x%7>=4) byte_edges[phase] |= mask;
                if (x%28>=25) word_edges[phase] |= mask;
            }
        for (unsigned phase=0;phase<4;++phase)
            if (all[phase]!=0xffff || byte_edges[phase]!=0xffff ||
                (phase!=0 && word_edges[phase]!=0xffff))
                throw std::runtime_error("missing DHGR serial-window/phase coverage");
        std::printf("Coverage: 64/64 DHGR windows/phases, 64/64 at byte crossings, 48/48 at possible word crossings\n");
    }
}
}
