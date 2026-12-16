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

