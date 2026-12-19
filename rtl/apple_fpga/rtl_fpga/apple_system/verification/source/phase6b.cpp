#include "phase6b.h"
#include "cpu_bus.h"
#include "spi_controller.h"

#include <optional>
#include <sstream>
#include <stdexcept>

namespace {

constexpr unsigned CONTROL=9, LO=10, HI=11, BANK=12, DATA_IN=13,
                   DATA_OUT=15, STATUS=16;
constexpr unsigned HALT=1, MEMORY=2, INC=4, CLR=8, READ=16, WRITE=32;
constexpr unsigned GRANT=1, BUSY=2, RD_DONE=4, ERROR=8, MODE=16,
                   HALT_REQ=32, WR_DONE=64, FAULT=128;
constexpr unsigned DONE_MASK=RD_DONE|WR_DONE;

void equal(unsigned actual, unsigned expected, const char* what) {
    if (actual != expected) {
        std::ostringstream s;
        s << what << ": expected $" << std::hex << expected
          << " got $" << actual;
        throw std::runtime_error(s.str());
    }
}
void require(bool condition, const char* what) {
    if (!condition)
        throw std::runtime_error(what);
}

// Halted-bus driver. No internal RTL signals are inspected. The actual
// memory pins alone drive MemoryModel, including unexpected requests;
// the independent expected request is used only for assertions.
struct Dma {
    Driver& d;
    SpiController spi;
    unsigned mode=0;
    bool halted=false;
    std::optional<MemoryRequest> expected;
    unsigned seen=0;
    unsigned delay=2;
    uint64_t slots=0;

    explicit Dma(Driver& driver):d(driver),spi(driver) {}

    void cycle() {
        auto& r=d.rtl;
        require(halted && r.core_halted, "halted cycle without CPU ack");
        std::optional<MemoryRequest> actual;
        for (unsigned i=0; i<2*d.half_period(); ++i) {
            r.cpu_rise_ce=i==0;
            r.cpu_fall_ce=i==d.half_period();
            r.cpu_done=0;
            r.cpu_rdata_valid=0;
            r.eval();

            if (i==0 && !r.cpu_sdram_n) {
                actual=MemoryRequest{r.cpu_addr,bool(r.cpu_rw),r.cpu_wdata};
                require(expected.has_value(), "unsolicited DMA memory request");
                equal(seen,0,"duplicate DMA memory request");
                equal(actual->address,expected->address,"DMA memory address");
                equal(actual->read,expected->read,"DMA memory direction");
                equal(actual->data,expected->data,"DMA memory data");
                equal(r.cpu_m1,0,"DMA instruction flag");
                ++seen;
            }
            if (i==delay && actual) {
                r.cpu_rdata=d.memory.respond(*actual);
                r.cpu_done=1;
                r.cpu_rdata_valid=actual->read;
                if (d.observe_memory) d.observe_memory(*actual);
            } else if (i==1 && !actual) {
                // A deselected bridge slot completes, but must not
                // override a mapped local or boot PROM response.
                r.cpu_done=1;
                r.cpu_rdata=0xe7;
                r.cpu_rdata_valid=0;
            }

            d.tick();
            equal(r.core_done,0,"DMA completion leaked to CPU");
            equal(r.core_rdata_valid,0,"DMA read-valid leaked to CPU");
            if (actual && i<d.half_period()-1) {
                equal(r.cpu_sdram_n,0,"memory select dropped in high phase");
                equal(r.cpu_addr,actual->address,"memory address changed");
                equal(r.cpu_rw,actual->read,"memory direction changed");
                equal(r.cpu_wdata,actual->data,"memory data changed");
            }
        }
        r.cpu_rise_ce=0;
        r.cpu_fall_ce=0;
        r.cpu_done=0;
        r.cpu_rdata_valid=0;
        r.eval();
        ++slots;
    }

    void idle(unsigned count=1) {
        while (count--) cycle();
    }

    SpiReply frame(unsigned selector, uint8_t value=0, unsigned half=6,
                   unsigned edges=14, bool jitter=true) {
        if (!halted)
            return spi.exchange(selector,value,half,edges,jitter);
        spi.start(selector,value,half,edges,0,true,jitter);
        unsigned n=0;
        while (spi.busy()) {
            require(++n<256,"SPI frame timeout");
            cycle();
        }
        cycle(); // falling publication and synchronized acknowledgement
        return spi.completed_reply();
    }

    unsigned status() { return frame(STATUS).data; }

    unsigned await(unsigned wanted) {
        for (unsigned n=0;n<32;++n) {
            const unsigned s=status();
            require(!(s&(FAULT|ERROR)),"DMA status error while awaiting completion");
            if (!(s&BUSY) && (s&DONE_MASK)==wanted) {
                equal(s&(GRANT|MODE|HALT_REQ),
                      GRANT|HALT_REQ|(mode?MODE:0),"DMA ownership changed");
                return s;
            }
        }
        throw std::runtime_error("DMA completion timeout");
    }

    void halt(unsigned target=0) {
        require(!halted,"already halted");
        // Ownership commands do not consume completion flags or data.
        const unsigned previous=status();
        const unsigned retained=previous & DONE_MASK;
        const uint8_t previous_data=frame(DATA_OUT).data;
        mode=target;
        frame(CONTROL,HALT|mode);
        equal(d.rtl.core_halt_request,1,"halt request missing");
        // The software CPU still executes full transactions until the
        // test CPU wrapper acknowledges the real last falling boundary.
        equal(status(),retained|HALT_REQ|(mode?MODE:0),"grant before CPU ack");
        d.read(0x0200);
        d.rtl.core_halted=1;
        halted=true;
        // Hold a potentially destructive CPU address while stopped.
        d.rtl.core_addr=0xc0f1;
        d.rtl.core_rw=0;
        d.rtl.core_wdata=0x99;
        d.rtl.core_m1=1;
        equal(status(),retained|HALT_REQ|GRANT|(mode?MODE:0),"grant after CPU ack");
        equal(frame(DATA_OUT).data,previous_data,"halt consumed DMA result");
    }

    void target(unsigned target) {
        frame(CONTROL,HALT|target);
        mode=target;
        equal(status()&(GRANT|MODE|HALT_REQ|BUSY|ERROR|FAULT),
              GRANT|HALT_REQ|(mode?MODE:0),"mode selection");
        d.verify_io_outputs();
    }

    void stage(uint32_t address, uint8_t value=0) {
        frame(LO,uint8_t(address));
        frame(HI,uint8_t(address>>8));
        frame(BANK,uint8_t(address>>16));
        frame(DATA_IN,value);
    }

    void expect_memory(uint32_t address, bool read, uint8_t data) {
        require(!expected,"pending expected memory");
        expected=MemoryRequest{address,read,uint8_t(read?0:data)};
        seen=0;
    }

    void check_memory() {
        if (expected) {
            equal(seen,1,"missing DMA memory request");
            if (!expected->read)
                d.expected_memory.at(expected->address)=expected->data;
            expected.reset();
        } else {
            equal(seen,0,"unexpected memory request");
        }
        seen=0;
    }

    // One mapped transaction. Oracles predict before command and commit
    // only after the real wire-reported DONE. No oracle drives selection.
    uint8_t mapped(Request req, std::optional<uint8_t> override_read={},
                   unsigned edges=14, bool staged=false, unsigned extra=0) {
        require(mode==0,"mapped transaction in direct mode");
        const auto m=d.reference.predict(req,d.boot_rom);
        auto wanted=m.local_data;
        if (m.owner==Owner::Memory) {
            expect_memory(m.address,req.read,req.data);
            if (req.read) wanted=d.expected_memory.at(m.address);
        } else if (m.owner==Owner::Local) {
            auto io=d.iou.read_value(req,d.rtl.v_blanking,d.rtl.CAS_IN);
            if (io) wanted=io;
        }
        if (override_read) wanted=override_read;
        if (!staged) stage(req.address,req.data);
        frame(CONTROL,HALT|(req.read?READ:WRITE)|extra,6,edges);
        await(req.read?RD_DONE:WR_DONE);
        check_memory();
        d.reference.commit(req);
        d.iou.commit(req);
        d.verify_io_outputs();
        if (!req.read) return 0;
        const uint8_t value=frame(DATA_OUT).data;
        if (wanted) equal(value,*wanted,"mapped read result");
        equal(frame(DATA_OUT,0xff).data,value,"non-destructive read result");
        return value;
    }

    uint8_t rd(uint16_t address, std::optional<uint8_t> value={}) {
        return mapped({address,true,0,false},value);
    }
    void wr(uint16_t address, uint8_t value=0) {
        mapped({address,false,value,false});
    }

    uint8_t direct(uint32_t address,bool read,uint8_t value=0,
                   bool staged=false,unsigned extra=0,unsigned edges=14) {
        require(mode==MEMORY,"direct transaction in mapped mode");
        expect_memory(address,read,value);
        if (!staged) stage(address,value);
        frame(CONTROL,HALT|MEMORY|(read?READ:WRITE)|extra,6,edges);
        await(read?RD_DONE:WR_DONE);
        check_memory();
        d.verify_io_outputs(); // direct access never changes Apple state
        if (!read) return 0;
        const auto result=frame(DATA_OUT).data;
        equal(result,d.expected_memory.at(address),"direct read result");
        return result;
    }

    void reject(unsigned command) {
        const unsigned before=status();
        frame(CONTROL,uint8_t(command));
        equal(status(),before|ERROR,"invalid command status");
        // No memory request is allowed by cycle() without an expectation.
        d.verify_io_outputs();
    }
    void clear() {
        const unsigned before=status();
        frame(CONTROL,HALT|mode|CLR);
        equal(status(),before&~ERROR,"clear error");
    }

    void resume() {
        const unsigned retained=status() & DONE_MASK;
        const uint8_t previous_data=frame(DATA_OUT).data;
        frame(CONTROL,0);
        equal(status(),retained,"release status and retained completion");
        equal(frame(DATA_OUT).data,previous_data,"resume consumed DMA result");
        equal(d.rtl.core_halt_request,0,"halt request not released");
        d.rtl.core_halted=0;
        halted=false;
        // First actual CPU access must go through ordinary RTL path.
        d.read(0x0200);
    }

    void reset() {
        spi.hold(true,false);
        d.reset();
        halted=false;
        mode=0;
        expected.reset();
        seen=0;
        equal(status(),0,"reset DMA status");
        equal(frame(DATA_OUT).data,0,"reset DMA result");
    }
};

void ownership(Dma& a) {
    a.stage(0x400,0x41);
    a.reject(HALT|WRITE);
    a.frame(CONTROL,CLR);
    a.halt();
    a.reject(READ);
    a.reject(HALT|MEMORY|READ);
    a.clear();
    a.idle(8);
    equal(a.frame(5).status,0,"halted CPU phantom mailbox");
    a.wr(0x400,0x41);
    a.rd(0x400);
    a.target(MEMORY);
    a.direct(0x400,true);
    a.target(0);
    a.resume();
    equal(a.d.read(0x400),0x41,"CPU read after DMA");
    a.d.write(0x400,0x42);
    a.halt(MEMORY);
    equal(a.direct(0x400,true),0x42,"DMA read after CPU");
    a.resume();
}

void mapped(Dma& a) {
    a.halt();
    for (unsigned address:{boot_prom::base-1,boot_prom::base,0xfeffu,0xff00u,0xfffcu,0xfffdu})
        a.rd(uint16_t(address));
    // Exercise IOU controls and every stable status byte (C010 keyboard
    // AKD/read-clear is tested separately with live peripherals).
    for (unsigned address=0xc050;address<=0xc05f;++address) {
        a.rd(uint16_t(address));
        a.wr(uint16_t(address));
    }
    for (unsigned address=0xc000;address<=0xc00f;++address)
        a.wr(uint16_t(address));
    for (unsigned address=0xc011;address<=0xc01f;++address)
        a.rd(uint16_t(address));
    a.rd(0xc030);
    a.wr(0xc021);
    a.wr(0xc000); // disable 80STORE
    a.wr(0xc003); a.wr(0xc005); a.wr(0xc009);
    for (unsigned bank=0;bank<16;++bank) {
        a.wr(0xc073,uint8_t(bank));
        a.wr(0x400,uint8_t(bank^0x80));
        a.rd(0x400);
        a.wr(0x10,uint8_t(bank^0x40));
        a.rd(0x10);
    }
    a.wr(0xc046);
    a.wr(0xc073,14);
    for (uint16_t sw:{uint16_t(0xc083),uint16_t(0xc08b)}) {
        a.rd(0xc082);
        a.rd(sw); a.rd(sw);
        a.wr(0xd123,0xab);
        a.rd(0xd123);
    }
    for (unsigned slot=1;slot<=7;++slot) {
        a.rd(uint16_t(0xc000+slot*256));
        a.rd(0xc800); a.rd(0xcfff);
    }
    a.resume();
}

void direct(Dma& a) {
    a.halt(MEMORY);
    for (unsigned bank=0;bank<17;++bank) {
        for (unsigned offset:{0u,0x400u,0xc030u,0xc050u,0xc073u,0xffffu}) {
            const uint32_t address=(bank<<16)|offset;
            a.direct(address,false,uint8_t(bank^offset^0x5a));
            a.direct(address,true);
        }
    }
    // Distinct per-bank sentinel, independent of current Apple MMU.
    for (unsigned bank=0;bank<17;++bank)
        a.direct((bank<<16)|0x400,true);
    a.target(0);
    a.rd(0xfffc); // direct write did not disable the boot overlay
    a.rd(0xc01a,0); // direct C050/C051 backing accesses do not set switches
    a.resume();
}

void increment(Dma& a) {
    a.halt(MEMORY);
    a.direct(0xfffe,false,0x31);
    for (unsigned i=1;i<=5;++i) {
        a.frame(DATA_IN,uint8_t(0x31+i));
        a.direct(0xfffe + i,false,uint8_t(0x31 + i),true,INC);
    }
    a.direct(0xfffe,true);
    for (unsigned i=1;i<=5;++i)
        a.direct(0xfffe + i,true,0,true,INC);
    a.direct(0x10ffff,true);
    a.reject(HALT|MEMORY|READ|INC);
    a.clear();
    a.target(0);
    a.reject(HALT|READ|INC);
    a.clear();
    a.rd(0xffff);
    a.reject(HALT|READ|INC);
    a.clear();
    a.resume();
}

void framing(Dma& a) {
    a.halt(MEMORY);
    a.stage(0x400,0x5a);
    // Every incomplete frame must preserve the staged value or control.
    for (unsigned n=0;n<13;++n) {
        for (unsigned sel:{LO,HI,BANK,DATA_IN,CONTROL})
            a.frame(sel,sel==CONTROL?uint8_t(HALT|MEMORY|WRITE):0xff,6,n);
        equal(a.status(),GRANT|HALT_REQ|MODE,"aborted DMA frame changed status");
    }
    a.direct(0x400,false,0x5a,true,0,13);
    // Incrementing write detects any replay from extra clocks.
    for (unsigned edges:{14u,15u,28u,42u,64u}) {
        const uint32_t address=0x400+(edges==14?1:edges==15?2:edges==28?3:edges==42?4:5);
        a.frame(DATA_IN,uint8_t(edges));
        a.direct(address,false,uint8_t(edges),true,INC,edges);
    }
    a.direct(0x400,true);
    for (unsigned sel:{14u,17u,18u,19u,20u,21u,22u,23u,24u,25u,26u,27u,28u,29u,30u,31u})
        equal(a.frame(sel,0xff).data,255,"reserved selector response");
    const unsigned s=a.status();
    for (unsigned n=0;n<13;++n) {
        a.frame(DATA_OUT,0xff,6,n);
        a.frame(STATUS,0xff,6,n);
        equal(a.status(),s,"aborted result/status read side effect");
        equal(a.frame(DATA_OUT).data,0x5a,"read result lost");
    }
    a.resume();
}

void peripherals(Dma& a) {
    a.halt();
    // Existing mailboxes, keyboard and joystick work without a CPU.
    a.frame(1,0xa5);
    a.frame(2,0xd3);
    equal(a.frame(5).status,6,"legacy pending flags while halted");
    a.rd(0xc0f3,0x80);
    a.rd(0xc0f2,0xa5);
    a.rd(0xc0f3,0);
    a.frame(18,1);
    a.rd(0xc000,0xd3);
    a.rd(0xc010,0xd3);
    a.rd(0xc000,0x53);
    a.rd(0xc010,0xd3);
    a.frame(18,0);
    a.rd(0xc010,0x53);
    a.wr(0xc0f1,0x69);
    equal(a.frame(0).data,0x69,"DMA generated mailbox TX");
    equal(a.frame(5).status,0,"DMA mailbox completion");
    a.frame(8,7);
    a.rd(0xc061,0x80); a.rd(0xc062,0x80); a.rd(0xc063,0x80);

    // Long charge, then elapsed physical phases in direct mode. The
    // captured paddle must discharge without executed CPU-side cycles.
    a.frame(3,255);
    a.rd(0xc070);
    a.rd(0xc064,0x80);
    a.target(MEMORY);
    a.frame(1,0x42);
    a.frame(2,0xc1);
    a.idle(13*256+8);
    equal(a.frame(5).status,6,"direct mode legacy mailbox publication");
    a.target(0);
    a.rd(0xc064,0);
    a.rd(0xc0f2,0x42);
    a.rd(0xc000,0xc1);
    a.wr(0xc010);
    a.resume();
}

void protection(Dma& a) {
    a.halt(MEMORY);
    a.direct(0x100000,false,0x81);
    a.direct(0x10fffc,false,0x12);
    a.target(0);
    a.rd(0xfffc); // boot PROM, not backing ROM
    a.wr(0xc046);
    a.rd(0xfffc); // downloaded backing byte
    a.target(MEMORY);
    a.stage(0x100000,0x99);
    a.reject(HALT|MEMORY|WRITE);
    a.clear();
    a.direct(0x100000,true);
    a.direct(0xfffff,false,0x75);
    a.reject(HALT|MEMORY|INC|WRITE);
    a.clear();
    a.stage(0x110000);
    a.reject(HALT|MEMORY|READ);
    a.clear();
    a.target(0);
    a.stage(0x10000);
    a.reject(HALT|READ);
    a.clear();
    a.wr(0xc005); a.wr(0xc073,15);
    a.wr(0x400,0x5b); // protected AUX15 selection aliases AUX0
    a.target(MEMORY);
    equal(a.direct(0x010400,true),0x5b,"post-boot mapped alias");
    a.direct(0x100000,true);
    a.resume();
}

void recovery(Dma& a) {
    a.halt(MEMORY);
    a.stage(0x400,0x77);
    // Hold genuine readiness low; command remains queued while SPI runs.
    a.d.rtl.cpu_ready=0;
    a.frame(CONTROL,HALT|MEMORY|WRITE);
    equal(a.status()&(GRANT|BUSY|DONE_MASK),GRANT|BUSY,"queued before ready");
    a.reject(0);
    a.stage(0x500,0x99);
    a.expect_memory(0x400,false,0x77);
    a.d.rtl.cpu_ready=1;
    a.idle(3);
    equal(a.status()&(BUSY|DONE_MASK|ERROR),WR_DONE|ERROR,"queued snapshot completion");
    a.check_memory();
    a.clear();

    // Reset with a queued write and an incomplete control frame.
    a.d.rtl.cpu_ready=0;
    a.stage(0x600,0x66);
    a.frame(CONTROL,HALT|MEMORY|WRITE);
    equal(a.status()&BUSY,BUSY,"queued reset setup");
    a.frame(CONTROL,0,6,10);
    a.reset();
    a.halt(MEMORY);
    a.direct(0x600,true);
    a.direct(0x400,true);
    a.resume();

    // Reset while CS is held low and SCLK is frozen. A partial frame
    // after reset release cannot commit CONTROL.
    a.spi.hold(false,true);
    a.d.reset();
    a.spi.start(CONTROL,HALT|MEMORY,6,14,0,false);
    a.spi.finish();
    equal(a.status(),0,"reset-era control replay");
    a.halt();
    a.rd(0xfffc);
    a.resume();
}

} // namespace

bool is_phase6b(const std::string& name) {
    return name=="dma_spi_ownership" || name=="dma_spi_mapped" ||
           name=="dma_spi_direct" || name=="dma_spi_increment" ||
           name=="dma_spi_framing" || name=="dma_spi_peripherals" ||
           name=="dma_spi_protection" || name=="dma_spi_recovery";
}

void run_phase6b(Driver& d,const std::string& name) {
    Dma a(d);
    if      (name=="dma_spi_ownership")   ownership(a);
    else if (name=="dma_spi_mapped")      mapped(a);
    else if (name=="dma_spi_direct")      direct(a);
    else if (name=="dma_spi_increment")   increment(a);
    else if (name=="dma_spi_framing")     framing(a);
    else if (name=="dma_spi_peripherals") peripherals(a);
    else if (name=="dma_spi_protection")  protection(a);
    else if (name=="dma_spi_recovery")    recovery(a);
    else throw std::runtime_error("unknown Phase 6B scenario");
    require(!a.halted,"test left CPU halted");
}
