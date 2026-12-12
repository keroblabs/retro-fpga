#pragma once
#include <array>
#include <cstdint>

namespace video {
constexpr unsigned width = 640, height = 480;
constexpr unsigned left = 40, top = 48, image_width = 560, image_height = 384;
enum class Mode { Text, Lores, Hires };
enum class Pattern { Baseline, AllGlyphs, HgrVectors, DhgrVectors };
struct Scenario {
    const char* name;
    Mode mode;
    bool wide, color, page2, alternate, mixed, text80;
    unsigned region;
    Pattern pattern = Pattern::Baseline;
    bool flash_cycle = false;
    // Dynamic test oracle state; zero preserves all static cases.
    unsigned scroll_rows = 0;
    unsigned edits = 0; // bit 0: earlier row/line, bit 1: later row/line
};
extern const Scenario scenarios[];
extern const unsigned scenario_count;
using Font = std::array<uint8_t, 4096>;

// Logical Apple addresses before physical SDRAM interleaving.
uint32_t address(const Scenario&, bool hires, unsigned line, unsigned column, bool aux);
uint8_t text_byte(const Scenario&, unsigned row, unsigned column, bool aux);
uint8_t lores_byte(const Scenario&, unsigned row, unsigned column, bool aux);
uint8_t hires_byte(const Scenario&, unsigned line, unsigned column, bool aux);
uint16_t rgb565(uint16_t rgb444);
uint16_t pixel(const Scenario&, const Font&, unsigned x, unsigned y, bool flash = false);
void verify_vector_coverage(const Scenario&);
}
