#include "rtl_model_sdram.h"
#include "rtl_model_vga.h"
#include "video_reference.h"
#include "rtl_spi.h"
#include "boot-download-v1.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace {
constexpr unsigned REFRESH_LIMIT = uint64_t(CLOCK_HZ) * INTEGRATION_REFI_NS / 1000000000;
constexpr unsigned ROM_BASE = 0x100000;
constexpr unsigned BOOT_BASE = 0xfee0;
#include "pin_observers.inc"

constexpr rom_image_t image{boot_download_v1, BOOT_DOWNLOAD_V1_LENGTH,
                            BOOT_DOWNLOAD_V1_CRC32, BOOT_DOWNLOAD_V1_SOURCE_ID};
constexpr std::array<uint8_t, 6> handoff{0x9c, 0x46, 0xc0, 0x6c, 0xfc, 0xff};
constexpr std::array<uint8_t, 5> pads{128, 128, 200, 100, 0};
constexpr std::array<uint8_t, 5> pad_selectors{3, 4, 6, 7, 8};

struct Hardware {
    model_test_t p;
    rtl_data_t pins{&p, 0, FALSE};
    Raster raster;
    MemoryMonitor sdram;
    PinSpi<Hardware> port{*this, 319000000};
    firmware_app_t app{};
    std::array<uint8_t, 288> prom{};
    std::array<uint8_t, 1024> text{};
    std::array<uint8_t, 65536> written{};
    std::array<unsigned, handoff.size()> handoff_written{};
    std::vector<uint8_t> backing, reply_expected;
    unsigned request_count = 0, received = 0, rom_writes = 0, release_count = 0;
    unsigned restore = 0, lc_protect_reads = 0, fail_fetches = 0, keyboard_reads = 0;
    bool reset_lo = false, reset_hi = false, boot_entry = false, handoff_entry = false;
    bool vector_lo = false, vector_hi = false, rom_entry = false, capture = false;
    unsigned selected_edges = 0, frame_word = 0, pad_frames = 0, reply_frames = 0;
    unsigned corrupt_byte = 0xffffffffu;
    uint8_t corrupt_mask = 0;
    unsigned last_address = 0, last_data = 0;
    std::optional<char> key_read;
    std::string keys_cleared, uart;
    size_t uart_index = 0;
    uint64_t uart_next = 0;
    unsigned paddle_trigger = 0;
    std::array<unsigned, 4> paddle_high{}, paddle_low{};

    Hardware()
    {
        std::ifstream boot(INTEGRATION_BOOT_ROM);
        unsigned value;
        for (auto& byte : prom) {
            require(bool(boot >> std::hex >> value) && value <= 255, "invalid FPGA boot PROM");
            byte = uint8_t(value);
        }
        require(!(boot >> value), "extra FPGA boot PROM bytes");
        std::ifstream canonical(INTEGRATION_ROM_BACKING, std::ios::binary);
        backing.assign(std::istreambuf_iterator<char>(canonical), {});
        require(backing.size() == 0x20000, "missing canonical ROM backing");
        text.fill(0xa0);
        p.clk = 0; p.reset_n = 0; p.spi_cs = 1; p.spi_clk = p.spi_mosi = 0;
        p.irq_n = p.nmi_n = p.abort_n = 1; p.CAS_IN = 0;
        p.sd_card_detect_n = 1; p.sd_spi_miso = 1;
        p.eval();
        rtl_sdram_bus_init(&pins, 0x1000000); // Default fill, never preloaded with a ROM or keyboard bytes.
        rtl_vga_bus_init(&pins, 0);
        rtl_vga_bus_set_retrace_callback(capture_frame);
    }

    ~Hardware()
    {
        rtl_vga_bus_set_retrace_callback(nullptr);
        rtl_vga_bus_destroy(); rtl_sdram_bus_destroy(); p.final();
    }

    uint64_t now() const { return uint64_t(pins.clock_counter) * 1000000 / CLOCK_HZ; }

    void check(bool ok, const char* message) const
    {
        if (ok) return;
        const auto& d = app.diag;
        std::cerr << "At " << now() << " simulated us, address=$" << std::hex << last_address
                  << " data=$" << last_data << std::dec << " frames=" << d.frames
                  << " selector=" << unsigned(d.last_selector) << " flags=" << unsigned(d.last_flags)
                  << " app stage/fault=" << d.stage << '/' << d.fault
                  << " CPU received=" << received << " firmware consumed=" << d.boot_bytes_consumed
                  << " physical image writes=" << rom_writes << " overlay releases=" << release_count << '\n';
        throw std::runtime_error(message);
    }

    void set_pin(spi_pin_t pin, bool level)
    {
        switch (pin) {
        case SPI_PIN_CS:
            if (!level && p.spi_cs) { frame_word = selected_edges = 0; }
            if (level && !p.spi_cs) {
                check(selected_edges == 14, "selected SPI clock count");
                const unsigned selector = frame_word >> 8;
                if (selector == SPI_CTRL2APL) {
                    check(pad_frames == pads.size(), "response before fixed paddles and buttons");
                    ++reply_frames;
                } else if (selector == SPI_KEYBOARD) {
                    check(app.diag.stage == APP_DOWNLOAD_COMPLETE, "key sent before download complete");
                } else if (selector != SPI_APL2CTRL && selector != SPI_POLL) {
                    check(!reply_frames && pad_frames < pads.size() &&
                          selector == pad_selectors[pad_frames] && uint8_t(frame_word) == pads[pad_frames],
                          "unexpected SPI selector/paddle order or value");
                    ++pad_frames;
                }
            }
            p.spi_cs = level;
            break;
        case SPI_PIN_SCK:
            if (!p.spi_cs && level && !p.spi_clk && ++selected_edges <= 13)
                frame_word = (frame_word << 1) | p.spi_mosi;
            p.spi_clk = level;
            break;
        case SPI_PIN_MOSI:
            // Only a negative test opts in to degrading MOSI, downstream
            // of the production driver's serializer. MISO is never mocked.
            if (!p.spi_cs && selected_edges >= 5 && selected_edges < 13 &&
                (frame_word >> (selected_edges - 5)) == SPI_CTRL2APL &&
                reply_frames == corrupt_byte && (corrupt_mask & (1u << (12 - selected_edges))))
                level = !level;
            p.spi_mosi = level;
            break;
        }
    }

    void watch_memory()
    {
        check(sdram.byte_writes.size() == 1, "expected a single physical byte lane");
        const auto w = sdram.byte_writes.front();
        if (w.address >= ROM_BASE && w.address < ROM_BASE + written.size()) {
            check(!release_count, "AUX15 written after overlay release");
            const auto offset = w.address - ROM_BASE;
            if (offset >= 0x1000) {
                check(offset < 0x3000 || offset >= 0x4000, "slot 3 exclusion violated");
                check(w.data == backing[offset] && ++written[offset] == 1,
                      "duplicated or incorrect physical ROM byte");
                ++rom_writes;
            }
        }
        // SDRAM interleaves MAIN onto odd byte addresses (AUX0 even).
        if (w.address & 1u) {
            const auto logical = w.address >> 1;
            if (logical >= 0x400 && logical < 0x800)
                text[logical - 0x400] = w.data;
            if (!release_count && logical >= 0x800 && logical < 0x800 + handoff.size()) {
                const auto n = logical - 0x800;
                check(w.data == handoff[n], "incorrect handoff physical byte");
                ++handoff_written[n];
            }
        }
    }

    void watch_cpu()
    {
        const unsigned addr = p.core_addr;
        const bool read = p.core_rw;
        const unsigned data = read ? p.core_rdata : p.core_wdata;
        last_address = addr; last_data = data;
        if (!rom_entry) {
            if (read && addr == 0xfffc) {
                check(data == (release_count ? 0x62 : 0xe0), "reset vector low");
                (release_count ? vector_lo : reset_lo) = true;
            }
            if (read && addr == 0xfffd) {
                check(data == (release_count ? 0xfa : 0xfe), "reset vector high");
                (release_count ? vector_hi : reset_hi) = true;
            }
            if (read && p.core_m1 && addr == BOOT_BASE) {
                check(reset_lo && reset_hi && data == prom.front(), "boot PROM entry");
                boot_entry = true;
            }
            if (!read && addr == 0xc0f1)
                check(boot_entry && data == IOMEM_BOOT_DOWNLOAD && ++request_count == 1,
                      "CPU did not issue one BOOT_DOWNLOAD");
            if (read && addr == 0xc0f2) {
                check(received < reply_expected.size() && data == reply_expected[received],
                      "unexpected response byte read by the CPU");
                ++received;
            }
            if (received == 1u + ROM_RESPONSE_SIZE && !release_count) {
                if (!read && addr == 0xc004) restore |= 1;
                if (!read && addr == 0xc008) restore |= 2;
                if (!read && addr == 0xc073 && !data) restore |= 4;
                if (read && addr == 0xc082) ++lc_protect_reads;
            }
            if (read && p.core_m1 && addr == 0x800) {
                check(received == 1u + ROM_RESPONSE_SIZE && rom_writes == 57344 &&
                      restore == 7 && lc_protect_reads == 2, "handoff before complete image or mapping restoration");
                check(std::all_of(handoff_written.begin(), handoff_written.end(),
                                  [](unsigned count) { return count == 1; }), "handoff frame writes");
                handoff_entry = true;
            }
            if (!read && addr == 0xc046)
                check(handoff_entry && ++release_count == 1, "unexpected overlay release");
            if (read && p.core_m1 && addr == ROM_RESET_VECTOR) {
                check(release_count == 1 && vector_lo && vector_hi && data == backing[addr],
                      "incorrect first downloaded instruction");
                rom_entry = true;
            }
            const unsigned fail_pc = prom[0xfffa - BOOT_BASE] | (prom[0xfffb - BOOT_BASE] << 8);
            if (read && p.core_m1 && addr == fail_pc && !release_count) ++fail_fetches;
        } else {
            if (read && addr >= 0xc000 && addr <= 0xc00f) {
                ++keyboard_reads;
                if (data & 0x80) key_read = char(data & 0x7f);
            } else if ((addr == 0xc010 || (!read && (addr & 0xfff0) == 0xc010)) && key_read) {
                keys_cleared += *key_read;
                key_read.reset();
            }
            if (addr == 0xc070) paddle_trigger = pins.clock_counter;
            if (read && addr >= 0xc064 && addr <= 0xc067 && paddle_trigger) {
                const unsigned n = addr - 0xc064;
                if (data & 0x80) {
                    paddle_high[n] = pins.clock_counter;
                    paddle_low[n] = 0;
                } else if (!paddle_low[n] && paddle_high[n] > paddle_trigger) {
                    paddle_low[n] = pins.clock_counter;
                    const unsigned length = pins.clock_counter - paddle_trigger;
                    const unsigned nominal = 13 * CPU_PERIOD * pads[n];
                    check(length + CPU_PERIOD >= nominal && length <= nominal + 14 * CPU_PERIOD,
                          "BASIC paddle D7 pulse width");
                }
            }
        }
    }

    void advance(unsigned count)
    {
        for (unsigned n = 0; n < count; ++n) {
            if (p.reset_n) {
                if (p.cpu_rise_ce) sdram.clear_transaction();
                sdram.sample(p, pins.clock_counter);
                if (sdram.write_commands) {
                    watch_memory();
                    sdram.clear_transaction();
                }
                if (p.cpu_retire && p.core_valid) watch_cpu();
                if (p.vga_pixel_ce) {
                    raster.sample(p);
                    if (capture) rtl_vga_bus_process(&pins);
                }
            }
            rtl_sdram_bus_process(&pins);
            p.clk = 1; p.eval(); p.clk = 0; p.eval();
            ++pins.clock_counter;
            if (p.cpu_bus_error || p.phase_overrun || p.fetch_error || p.video_underrun ||
                p.core_halt_request || p.core_halted)
                check(false, "CPU/SDRAM/VGA sticky error or unexpected DMA halt");
        }
    }

    void step()
    {
        const auto before = pins.clock_counter;
        app_step(&app, now());
        if (before == pins.clock_counter) port.delay_us(2);
    }

    static bool uart_read(void* ctx, uint8_t* data, uint8_t* errors)
    {
        auto& h = *static_cast<Hardware*>(ctx);
        if (h.uart_index == h.uart.size() || h.now() < h.uart_next) return false;
        *data = uint8_t(h.uart[h.uart_index++]);
        *errors = 0;
        h.uart_next += 1042; // 9600 baud, 8N1; delivery uses simulated elapsed time.
        return true;
    }

    void enqueue(std::string bytes)
    {
        check(uart_index == uart.size(), "previous UART input not drained");
        uart = std::move(bytes);
        uart_index = 0; uart_next = now();
    }

    void check_wait_screen()
    {
        constexpr char prompt[] = "1ST BOOT - WAIT";
        for (unsigned n = 0; n < sizeof(prompt) - 1; ++n)
            check(text[n] == (prompt[n] | 0x80), "bootstrap text not written to main SDRAM");
        if (!capture) return;
        std::ifstream font_file(INTEGRATION_CHAR_ROM);
        video::Font font{};
        unsigned glyph_byte;
        for (auto& byte : font) {
            check(bool(font_file >> std::hex >> glyph_byte) && glyph_byte <= 255, "invalid character ROM");
            byte = uint8_t(glyph_byte);
        }
        for (unsigned y = 0; y < video::height; ++y) for (unsigned x = 0; x < video::width; ++x) {
            uint16_t want = 0;
            if (x >= video::left && x < video::left + video::image_width &&
                y >= video::top && y < video::top + video::image_height) {
                const unsigned col = (x - video::left) / 14, line = (y - video::top) / 2;
                const unsigned c = line < 8 && col < sizeof(prompt) - 1 ? prompt[col] | 0x80 : 0xa0;
                const unsigned glyph = (c >= 0xc0 ? 3 : 2) * 512 + (c & 63) * 8 + line % 8;
                if (font[glyph] & (1u << (((x - video::left) / 2) % 7))) want = 0xf79e;
            }
            check(captured[2 * y * SDL_SCREEN_WIDTH + 2 * x] == want, "bootstrap VGA pixel differs");
        }
    }

    void bootstrap(bool verify_vga)
    {
        capture = verify_vga;
        advance(40); p.reset_n = 1;
        for (const uint64_t until = now() + 20000; !request_count && now() < until;)
            advance(CPU_PERIOD);
        check(request_count == 1 && boot_entry && p.SD_ready, "boot PROM did not reach command write");
        if (verify_vga)
            for (const uint64_t until = now() + 80000; raster.frames < 2 && now() < until;)
                advance(4 * CPU_PERIOD);
        check(!verify_vga || raster.frames >= 2, "no settled VGA boot frame");
        check_wait_screen();
        capture = false;
        check(!received && !release_count && !rom_writes, "bootstrap progressed without service");
    }

    void start_firmware(bool good_image = true)
    {
        reply_expected = {0x60, 0, 0xe0, 0x13};
        if (good_image)
            reply_expected.insert(reply_expected.end(), boot_download_v1, boot_download_v1 + BOOT_DOWNLOAD_V1_LENGTH);
        else
            reply_expected = {0x60, 1, 0, 0};
        if (corrupt_byte < reply_expected.size()) reply_expected[corrupt_byte] ^= corrupt_mask;
        app_init(&app, port.bus(), good_image ? image : rom_image_t{}, uart_read, this);
    }

    void interrupt_download()
    {
        bootstrap(false);
        start_firmware();
        for (const uint64_t until = now() + 10000; now() < until && app.diag.boot_bytes_consumed < 16;)
            step();
        check(received == 16 && rom_writes > 0, "partial download did not start");
        port.delay_us(10000); // Truncated service: the FPGA waits for the next byte.
        check(received == 16 && !release_count && !fail_fetches, "truncated image escaped boot overlay");

        // Hold FPGA reset until the old service has seen the invalid SPI reply.
        p.reset_n = 0;
        advance(CPU_PERIOD);
        step();
        check(app.diag.fault == APP_FAULT_WIRE && p.spi_cs && !p.spi_clk,
              "independent FPGA reset did not fault active firmware");
        const auto frames = app.diag.frames;
        for (unsigned n = 0; n < 50; ++n) step();
        check(app.diag.frames == frames, "faulted firmware replayed a partial stream suffix");

        // New evidence counters only: preserve the same RTL model, SDRAM
        // contents, and oscillator. FPGA reset is still asserted.
        sdram = {};
        raster = {};
        rtl_vga_bus_init(&pins, 0);
        written.fill(0);
        request_count = received = rom_writes = 0;
        reset_lo = reset_hi = boot_entry = false;
        pad_frames = reply_frames = 0;
    }

    std::vector<std::string> screen_lines() const
    {
        std::vector<std::string> out;
        for (unsigned r = 0; r < 24; ++r) {
            std::string line;
            for (unsigned c = 0; c < 40; ++c) {
                const uint8_t cell = text[(r & 7) * 0x80 + (r >> 3) * 0x28 + c];
                line += char(cell < 0x40 ? cell | 0x40 : cell & 0x7f);
            }
            const size_t first = line.find_first_not_of(' ');
            if (first != std::string::npos) out.push_back(line.substr(first, line.find_last_not_of(' ') - first + 1));
        }
        return out;
    }

    void dump_screen() const
    {
        for (const auto& line : screen_lines()) std::cerr << '|' << line << "|\n";
    }

    void download()
    {
        enqueue("ignore this input before BASIC\r");
        const uint64_t until = now() + 14000000;
        while (now() < until && app.diag.stage != APP_FAULT &&
               (!rom_entry || app.diag.stage != APP_DOWNLOAD_COMPLETE)) step();
        check(app.diag.stage == APP_DOWNLOAD_COMPLETE && rom_entry && !fail_fetches &&
              received == reply_expected.size() && app.diag.boot_bytes_consumed == received &&
              reply_frames == received && rom_writes == 57344 && release_count == 1,
              "autonomous boot download incomplete");
        for (unsigned n = 0x1000; n < written.size(); ++n)
            check(written[n] == (n < 0x3000 || n >= 0x4000), "physical ROM coverage or slot 3 hole");
        check(raster.frames > 2 && app.keyboard.suppressed && keys_cleared.empty(), "boot UART not suppressed");
        std::cout << "Downloaded " << received << " bytes, " << rom_writes << " AUX15 writes in "
                  << app.diag.download_us << " simulated us (" << CLOCK_HZ << " Hz)" << std::endl;
    }

    void wait_basic()
    {
        const uint64_t until = now() + 2000000;
        for (; now() < until && app.diag.stage != APP_FAULT; step()) {
            const auto lines = screen_lines();
            if (!lines.empty() && lines.back() == "]" && keyboard_reads > 16) return;
        }
        dump_screen();
        check(false, "original Apple ROM did not reach Applesoft input");
    }

    int command(const std::string& serial, const std::string& echo, const std::string& expected_keys)
    {
        // Give the prior paddle charge/release cycle time to finish.
        for (const uint64_t ready = now() + 10000; now() < ready;) step();
        const size_t before = keys_cleared.size();
        const uint32_t delivered = app.keyboard.delivered;
        enqueue(serial);
        for (const uint64_t until = now() + 500000; now() < until && app.diag.stage != APP_FAULT; step()) {
            if (app.keyboard.delivered < delivered + expected_keys.size() || uart_index != uart.size()) continue;
            const auto lines = screen_lines();
            if (lines.size() < 3 || lines.back() != "]" || lines[lines.size() - 3] != echo) continue;
            const auto& answer = lines[lines.size() - 2];
            if (answer.empty() || answer.size() > 3 || answer.find_first_not_of("0123456789") != std::string::npos)
                continue;
            check(keys_cleared.substr(before) == expected_keys, "Apple keyboard strobe order/clear");
            check(!app.keyboard.count && !app.keyboard.dropped, "keyboard input was lost");
            return std::stoi(answer);
        }
        dump_screen();
        std::cerr << "Expected echo " << echo << "; firmware keyboard delivered=" << app.keyboard.delivered
                  << " CPU keys cleared=" << keys_cleared.size() << '\n';
        check(false, "BASIC did not display the typed command and numeric result");
        return -1;
    }
};

void basic()
{
    Hardware h;
    h.interrupt_download();
    // On RP2040 restart the application is initialized with the FPGA held
    // in reset, like the new startup sequence; no old stream is resumed.
    h.start_firmware();
    h.bootstrap(true);
    h.download();
    h.wait_basic();
    h.check(h.command("print 2+9\x7f" "3\r\n", "]PRINT 2+3", "PRINT 2+9\b" "3\r") == 5,
            "BASIC arithmetic/editing result");
    std::array<int, 4> readings{};
    for (unsigned repeat = 0; repeat < 2; ++repeat) {
        for (unsigned n = 0; n < readings.size(); ++n) {
            const auto expr = " PDL(" + std::to_string(n) + ')';
            const int v = h.command("print" + expr + '\r', "]PRINT" + expr, "PRINT" + expr + '\r');
            h.check(v >= 0 && v <= 255 && h.paddle_low[n] > h.paddle_high[n] && h.paddle_high[n],
                    "missing real paddle sense transition or out-of-range BASIC reading");
            if (repeat) h.check(v == readings[n], "paddle results changed on repeat");
            else readings[n] = v;
        }
    }
    h.check(readings == std::array<int, 4>{151, 151, 236, 118}, "BASIC paddle reference readings");
    std::cout << "BASIC: PRINT 2+3 = 5; PDL(0..3) =";
    for (int v : readings) std::cout << ' ' << v;
    std::cout << " (two readings per channel)\n";
}

void boot_errors()
{
    // Alter only the outgoing pin of an otherwise valid stream. The FPGA
    // must keep its overlay; communication stops once consumption times out.
    for (auto [index, mask] : std::array<std::pair<unsigned, unsigned>, 4>{{{1,1},{2,1},{4,2},{4,1}}}) {
        Hardware h;
        h.bootstrap(false);
        h.corrupt_byte = index; h.corrupt_mask = uint8_t(mask);
        h.start_firmware();
        for (const uint64_t until = h.now() + 280000; h.now() < until && h.app.diag.stage != APP_FAULT;)
            h.step();
        h.check(h.fail_fetches && !h.release_count && !h.rom_entry && !h.rom_writes &&
                h.app.diag.fault == APP_FAULT_BYTE_TIMEOUT && h.received == index + 1 &&
                h.reply_frames == index + 2, "malformed envelope/header was not safely rejected");
        for (unsigned n = 0; n < 128; ++n) h.step();
        h.check(h.reply_frames == index + 2, "firmware replayed after timeout");
    }
    {
        Hardware h;
        h.bootstrap(false);
        h.start_firmware(false);
        for (const uint64_t until = h.now() + 280000; h.now() < until && h.app.diag.stage != APP_FAULT;)
            h.step();
        // The real boot PROM stops reading after error status. Zero-length
        // error bytes are not consumed; never force them through its mailbox.
        h.check(h.app.diag.fault == APP_FAULT_BYTE_TIMEOUT && h.received == 2 && h.fail_fetches &&
                !h.rom_writes && !h.release_count && h.reply_frames == 3, "unavailable image fault");
    }
}
} // namespace

int main(int argc, char** argv)
{
    Verilated::commandArgs(argc, argv);
    Verilated::threadContextp()->threads(1);
    const std::string test = argc == 2 ? argv[1] : "";
    const auto start = std::chrono::steady_clock::now();
    try {
        if (test == "basic_keyboard_paddles") basic();
        else if (test == "boot_errors") boot_errors();
        else if (test == "sd_rom_download") {
            Hardware h;
            h.check(h.backing[0x7001] == 0x20 && h.backing[0x70fe] == 0x9f,
                "SD driver missing from production download");
            h.bootstrap(false);
            h.start_firmware();
            h.download();
        }
        else throw std::runtime_error("unknown real FPGA case");
        const auto wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::cout << "PASS firmware " << test << ' ' << CLOCK_HZ << " Hz in " << wall << " wall seconds\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL firmware " << test << ' ' << CLOCK_HZ << " Hz: " << e.what() << '\n';
        return 1;
    }
}