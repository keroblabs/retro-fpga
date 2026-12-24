#include "Vapple_system_spi.h"
#include "Vapple_system_paddle.h"
#include "rtl_spi.h"
#include <array>
#include <iostream>

namespace {
struct Boundary {
    Vapple_system_spi p;
    uint64_t cycles = 0;
    PinSpi<Boundary> port{*this, 173000000};
    bool post_at_select = false;

    Boundary()
    {
        p.spi_cs = 1;
        p.spi_clk = p.spi_mosi = p.clk = 0;
        p.v_blanking = 0;
        p.debug_data = 0xff;
        p.reg_wr_data = p.dma_status = p.dma_data_out = 0;
        p.reg_wr_pending_set = p.reg_rd_pending_clr = p.reg_kbd_pending_clr = 1;
        reset();
    }

    void advance(unsigned count)
    {
        for (unsigned n = 0; n < count; ++n, ++cycles) {
            const auto phase = cycles % CPU_PERIOD;
            p.cpu_rise_ce = phase == 0;
            p.cpu_fall_ce = phase == CPU_PERIOD / 2;
            p.clk = 1; p.eval(); p.clk = 0; p.eval();
        }
    }

    void reset()
    {
        p.reset = 0; p.cpu_reset_n = 1; advance(13);
        p.reset = 1; advance(11);
    }

    void set_pin(spi_pin_t pin, bool level)
    {
        switch (pin) {
        case SPI_PIN_CS:
            p.spi_cs = level;
            if (!level && post_at_select)
                p.reg_wr_pending_set = 0;
            break;
        case SPI_PIN_MOSI: p.spi_mosi = level; break;
        case SPI_PIN_SCK: p.spi_clk = level; break;
        }
    }

    spi_reply_t frame(uint8_t selector, uint8_t data = 0, unsigned half_period_ns = SPI_DEFAULT_HALF_PERIOD_NS)
    {
        const auto bus = port.bus(half_period_ns);
        spi_reply_t reply{};
        require(spi_frame(&bus, selector, data, &reply), "SPI pin exchange");
        require(p.spi_cs && !p.spi_clk && !p.spi_mosi, "SPI idle on return");
        return reply;
    }

    void poll(uint8_t expected)
    {
        const auto r = frame(SPI_POLL);
        require(r.flags == expected && r.data == 0xff, "poll flags or data differ");
    }

    void cpu_request(uint8_t data)
    {
        p.reg_wr_data = data; p.reg_wr_pending_set = 0;
        advance(CPU_PERIOD); p.reg_wr_pending_set = 1;
        advance(CPU_PERIOD);
    }

    void cpu_clear()
    {
        p.reg_rd_pending_clr = p.reg_kbd_pending_clr = 0;
        advance(CPU_PERIOD);
        p.reg_rd_pending_clr = p.reg_kbd_pending_clr = 1;
        advance(CPU_PERIOD);
    }
};

void spi_wire()
{
    Boundary h;
    const std::array<uint8_t, 4> samples{0, 0xff, 0xa5, 0x5a};
    require(h.p.reg_paddle_0 == 128 && h.p.reg_paddle_1 == 200 &&
            h.p.reg_paddle_2 == 70 && h.p.reg_paddle_3 == 90, "RTL reset paddle defaults");
    for (unsigned flags = 0; flags < 8; ++flags) {
        // Vary the wire/CPU phase on every case.
        h.advance(17 + flags);
        const auto byte = samples[flags % samples.size()];
        if (flags & SPI_FLAG_REQUEST) h.cpu_request(byte);
        if (flags & SPI_FLAG_RESPONSE) h.frame(SPI_CTRL2APL, byte);
        if (flags & SPI_FLAG_KEY) h.frame(SPI_KEYBOARD, byte);
        h.poll(flags); h.poll(flags);
        require(bool(h.p.reg_wr_pending_state) == bool(flags & 1), "poll consumed a request");
        if (flags & SPI_FLAG_RESPONSE) {
            h.frame(SPI_CTRL2APL, uint8_t(~byte)); // directed RTL busy write rejection
            require(h.p.reg_rd_pending_state && h.p.reg_rd_data == byte, "busy IOMEM overwritten");
        }
        if (flags & SPI_FLAG_KEY) {
            h.frame(SPI_KEYBOARD, uint8_t(~byte));
            require(h.p.reg_kbd_pending_state && h.p.reg_kbd_data == (byte & 0x7f),
                    "busy keyboard overwritten");
        }
        const auto r = h.frame(SPI_APL2CTRL);
        require(r.flags == flags && r.data == ((flags & 1) ? byte : 0xff), "request data or snapshot");
        h.poll(flags & ~SPI_FLAG_REQUEST);
        h.cpu_clear();
        h.poll(0);
    }
    for (auto byte : samples) {
        h.cpu_request(byte);
        const auto r = h.frame(SPI_APL2CTRL, 0, 5000);
        require(r.flags == 1 && r.data == byte && !h.p.reg_wr_pending_state, "diagnostic bitrate request");
        h.frame(SPI_CTRL2APL, byte);
        require(h.p.reg_rd_pending_state && h.p.reg_rd_data == byte, "IOMEM byte data");
        h.cpu_clear();
    }
    h.p.reg_wr_data = 0x5a;
    h.post_at_select = true;
    const auto stale = h.frame(SPI_APL2CTRL);
    h.post_at_select = false;
    h.p.reg_wr_pending_set = 1;
    require(stale.flags == 0 && stale.data == 0xff && h.p.reg_wr_pending_state,
            "read consumed a later request than it advertised");
    require(h.frame(SPI_APL2CTRL).data == 0x5a, "later request was lost");

    h.frame(SPI_PDL0, 128); h.frame(SPI_PDL1, 128);
    h.frame(SPI_PDL2, 200); h.frame(SPI_PDL3, 100);
    h.frame(SPI_BUTTONS, 7);
    h.advance(CPU_PERIOD); // The faster frame can finish before the next CPU falling phase.
    require(h.p.reg_paddle_0 == 128 && h.p.reg_paddle_1 == 128 &&
            h.p.reg_paddle_2 == 200 && h.p.reg_paddle_3 == 100 &&
            h.p.reg_sw0 && h.p.reg_sw1 && h.p.reg_sw2, "pad/button publishing");
    h.frame(SPI_BUTTONS, 0);
    h.advance(CPU_PERIOD);
    require(!(h.p.reg_sw0 || h.p.reg_sw1 || h.p.reg_sw2), "buttons not released");

    h.frame(SPI_KEYBOARD_AKD, 1);
    h.advance(CPU_PERIOD);
    require(h.p.reg_kbd_akd && !h.p.reg_kbd_pending_state, "AKD must not post a key");
    h.frame(SPI_KEYBOARD, 0x0b);
    h.advance(CPU_PERIOD);
    require(h.p.reg_kbd_akd && h.p.reg_kbd_pending_state, "arrow press");
    h.frame(SPI_KEYBOARD_AKD, 0);
    h.advance(CPU_PERIOD);
    require(!h.p.reg_kbd_akd && h.p.reg_kbd_pending_state && h.p.reg_kbd_data == 0x0b,
            "AKD release must not clear or overwrite key");
    h.cpu_clear();
    h.frame(SPI_KEYBOARD_AKD, 1);
    h.advance(CPU_PERIOD);
    require(h.p.reg_kbd_akd && !h.p.reg_kbd_pending_state, "AKD without strobe");
    require(h.p.cpu_irq_n, "IRQ starts released");
    h.frame(SPI_MOUSE_IRQ, 1);
    h.advance(CPU_PERIOD);
    require(!h.p.cpu_irq_n, "IRQ assertion");
    h.frame(SPI_MOUSE_IRQ, 0xff);
    h.advance(CPU_PERIOD);
    require(!h.p.cpu_irq_n, "invalid IRQ payload must be ignored");
    h.poll(0);
    require(!h.p.cpu_irq_n, "poll must not release IRQ");
    h.frame(SPI_MOUSE_IRQ, 0);
    h.advance(CPU_PERIOD);
    require(h.p.cpu_irq_n, "IRQ release");
    require(h.frame(SPI_VBL_COUNT).data==0, "VBL reset counter");
    h.p.v_blanking=1; h.advance(CPU_PERIOD);
    require(h.frame(SPI_VBL_COUNT).data==1, "VBL rising edge");
    require(h.frame(SPI_VBL_COUNT).data==1, "VBL high must not count twice");
    h.p.v_blanking=0; h.advance(CPU_PERIOD);
    h.p.v_blanking=1; h.advance(CPU_PERIOD);
    require(h.frame(SPI_VBL_COUNT).data==2, "second VBL edge");
    h.p.v_blanking=0;
    h.frame(SPI_MOUSE_IRQ, 1);
    h.advance(CPU_PERIOD);
    h.p.cpu_reset_n=0; h.advance(CPU_PERIOD);
    require(h.p.cpu_irq_n, "CPU reset releases IRQ");
    h.p.cpu_reset_n=1; h.advance(CPU_PERIOD);
    require(h.p.cpu_irq_n, "IRQ stays released after CPU reset");
    h.frame(SPI_MOUSE_IRQ, 1);
    h.advance(CPU_PERIOD);
    h.p.spi_cs = 0; h.advance(8); h.reset();
    require(!h.p.reg_kbd_akd && h.p.cpu_irq_n, "hard reset clears AKD and IRQ");
    // Deliberate partial frame while CS stays asserted through reset. No
    // legitimate bitbang frame is allowed until after CS-high/SCK-low idle.
    const unsigned pattern = (SPI_CTRL2APL << 8) | 0x5a;
    for (unsigned mask = 1u << 12; mask; mask >>= 1) {
        h.p.spi_mosi = (pattern & mask) != 0;
        h.advance(10); h.p.spi_clk = 1;
        h.advance(10); h.p.spi_clk = 0;
    }
    require(!h.p.reg_rd_pending_state && h.p.reg_rd_data == 0, "reset-era frame replayed");
    h.frame(SPI_CTRL2APL, 0x5a);
    h.advance(CPU_PERIOD);
    require(h.p.reg_rd_pending_state && h.p.reg_rd_data == 0x5a, "SPI failed to rearm after reset");
}

void paddle_edges()
{
    Vapple_system_paddle p;
    unsigned cycles = 0;
    auto tick = [&]() {
        p.cpu_rise_ce = cycles++ % CPU_PERIOD == 0;
        p.clk = 1; p.eval(); p.clk = 0; p.eval();
    };
    p.PDL_STROBE_n = 1;
    p.RESET = 0; tick(); p.RESET = 1;
    p.PDL_VALUE_0 = 0; p.PDL_VALUE_1 = 128; p.PDL_VALUE_2 = 200; p.PDL_VALUE_3 = 255;
    while (cycles % CPU_PERIOD) tick();
    p.PDL_STROBE_n = 0; tick(); p.PDL_STROBE_n = 1;
    require(p.PDL0 && p.PDL1 && p.PDL2 && p.PDL3, "trigger did not start paddle pulses");
    p.PDL_VALUE_1 = 2;  // already snapshotted; new value is for next trigger only
    std::array<unsigned, 4> falling{};
    for (unsigned n = 1; n <= 256 * 13 * CPU_PERIOD; ++n) {
        tick();
        const std::array<unsigned, 4> pdl{p.PDL0, p.PDL1, p.PDL2, p.PDL3};
        for (unsigned i = 0; i < pdl.size(); ++i)
            if (!pdl[i] && !falling[i]) falling[i] = n;
    }
    const unsigned quantum = 13 * CPU_PERIOD;
    require(falling == std::array<unsigned, 4>{CPU_PERIOD, 128 * quantum + CPU_PERIOD,
                200 * quantum + CPU_PERIOD, 255 * quantum + CPU_PERIOD}, "paddle widths");
    while (cycles % CPU_PERIOD) tick();
    p.PDL_STROBE_n = 0; tick(); p.PDL_STROBE_n = 1;
    require(p.PDL1, "second paddle trigger");
    for (unsigned n = 1; n < 2 * quantum + CPU_PERIOD; ++n) tick();
    require(p.PDL1, "next paddle value expired early");
    tick();
    require(!p.PDL1, "next trigger did not use updated paddle setting");
    p.final();
}
} // namespace

int main(int argc, char** argv)
{
    Verilated::commandArgs(argc, argv);
    Verilated::threadContextp()->threads(1);
    try {
        spi_wire();
        paddle_edges();
        std::cout << "PASS firmware spi_wire " << CLOCK_HZ << " Hz\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL firmware spi_wire " << CLOCK_HZ << " Hz: " << e.what() << '\n';
        return 1;
    }
}