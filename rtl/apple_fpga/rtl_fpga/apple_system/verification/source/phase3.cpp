#include "phase3.h"
#include "cpu_bus.h"
#include "spi_controller.h"
#include <array>
#include <sstream>
#include <stdexcept>

namespace {
void equal(unsigned actual,unsigned expected,const char* what) {
    if(actual!=expected) {
        std::ostringstream s;
        s<<what<<" expected $"<<std::hex<<expected<<" got $"<<actual;
        throw std::runtime_error(s.str());
    }
}
void status(SpiController& spi,unsigned expected,unsigned half=6) {
    auto r=spi.exchange(5,0,half);
    equal(r.samples,14,"frame clocks");
    equal(r.status,expected,"SPI preamble status");
    equal(r.data,255,"status-only reply");
}
void tx_flag(Driver& d,bool pending) {
    equal(d.read(0xc0f1),pending?128:0,"CPU TX busy");
}
void rx_flag(Driver& d,bool pending) {
    equal(d.read(0xc0f3),pending?128:0,"CPU RX ready");
}
void kbd_flag(Driver& d,bool pending) {
    equal(d.read(0xc000)&0x80,pending?128:0,"keyboard strobe");
}
void send_cpu(Driver& d,unsigned value) {
    d.write(0xc0f1,uint8_t(value));
}
void consume_rx(Driver& d,unsigned value) {
    equal(d.read(0xc0f2),value,"CPU RX payload");
}
void idle_mailboxes(Driver& d,SpiController& spi) {
    tx_flag(d,false);rx_flag(d,false);kbd_flag(d,false);status(spi,0);
}
void tx_bytes(Driver& d,SpiController& spi) {
    for(unsigned v=0;v<256;++v) {
        send_cpu(d,v);
        tx_flag(d,true);
        // A write to an occupied mailbox must not replace its byte.
        send_cpu(d,v^255);
        auto r=spi.exchange(0,0,uint8_t(4+v%13),14,bool(v&1));
        equal(r.status,1,"TX advertised");equal(r.data,v,"TX byte");
        tx_flag(d,false);
        r=spi.exchange(0,0,6);
        equal(r.status,0,"empty TX status");equal(r.data,255,"empty TX data");
    }
}
void rx_bytes(Driver& d,SpiController& spi) {
    for(unsigned v=0;v<256;++v) {
        auto r=spi.exchange(1,uint8_t(v),4+v%13,14,bool(v&1));
        equal(r.status,0,"empty RX status");equal(r.data,255,"RX reply");
        rx_flag(d,true);
        r=spi.exchange(1,uint8_t(v^255),7);
        equal(r.status,2,"RX backpressure");
        d.write(0xc0f2,0x35); d.write(0xc0f3,0x9a);
        rx_flag(d,true);consume_rx(d,v);rx_flag(d,false);
        consume_rx(d,0);
        status(spi,0);
    }
}
void sd_iomem(Driver& d,SpiController& spi) {
    d.rtl.sd_card_detect_n=0;
    unsigned n=0;
    while((d.read(0xc0f4)&0x40) && n++<20000) {}
    equal(d.read(0xc0f4),0x10,"SD start-up finished with card present");
    equal(d.read(0xc0f8),(SYSTEM_CLOCK_HZ+799999)/800000-1,"initial SD divider");

    // Prepare the SD buffer while the Apple->RP2040 mailbox is empty.
    // Test command/divider and reserved writes that used to alias IOMEM TX.
    d.write(0xc0f4,0xa0); d.write(0xc0f5,0x11);
    d.write(0xc0f4,0x20); d.write(0xc0f6,0x31); d.write(0xc0f6,0x62);
    d.write(0xc0f8,0x35); d.write(0xc0f9,0x12);
    for(auto a:{0xc0f0,0xc0fd,0xc0fe,0xc0ff}) {
        d.write(uint16_t(a),0x60); equal(d.read(uint16_t(a)),0,"unclaimed Slot 7 offset");
    }
    tx_flag(d,false); status(spi,0);

    spi.exchange(1,0xe7); // pending reply must survive SD buffer/length reads
    d.write(0xc0f4,0x20);
    equal(d.read(0xc0f6),0x31,"SD first buffered byte");
    equal(d.read(0xc0fa),0,"SD length low");
    equal(d.read(0xc0fb),0,"SD length high");
    rx_flag(d,true); tx_flag(d,false); status(spi,2);
    send_cpu(d,0xa0);
    d.write(0xc0f2,0x88); d.write(0xc0f3,0x40);
    tx_flag(d,true); rx_flag(d,true);
    equal(spi.exchange(0).data,0xa0,"canonical IOMEM TX");
    consume_rx(d,0xe7);
    // An IOMEM cycle must not advance, reset, or write the SD buffer.
    equal(d.read(0xc0f6),0x62,"SD buffer offset survives IOMEM access");
    equal(d.read(0xc0f8),0x35,"SD divider low survives IOMEM access");
    equal(d.read(0xc0f9),0x12,"SD divider high survives IOMEM access");
    equal(d.read(0xc0f4),0x10,"IOMEM did not start an SD command");
    equal(d.rtl.sd_spi_cs_n,1,"SD remains deselected");
    idle_mailboxes(d,spi);

    // An actual SPI transfer must not block the RP2040 transport. With no
    // card response, CMD0 ends in the expected R1 timeout. Writing divider
    // zero also confirms the integrated board's minimum half-period.
    auto schedule=d.before_tick;
    bool sck=d.rtl.sd_spi_sclk, concurrent=false;
    unsigned edges=0;
    uint64_t last=0;
    d.before_tick=[&] {
        schedule();
        concurrent|=!d.rtl.sd_spi_cs_n && !d.rtl.spi_cs;
        if(sck!=bool(d.rtl.sd_spi_sclk)) {
            if(edges && d.cycles-last<4) throw std::runtime_error("SD SPI divider floor");
            ++edges; last=d.cycles; sck=d.rtl.sd_spi_sclk;
        }
    };
    d.write(0xc0f8,0); d.write(0xc0f9,0);
    d.write(0xc0f4,0x80);
    for(unsigned byte=0;byte<5;++byte) d.write(0xc0f5,0);
    d.write(0xc0f4,0x40);
    equal(d.read(0xc0f4),0x50,"CMD0 busy");
    spi.exchange(1,0xa5);
    d.read(0xc0f6); consume_rx(d,0xa5);
    for(unsigned attempt=0;attempt<100 && (d.read(0xc0f4)&0x40);++attempt) {}
    equal(d.read(0xc0f7),2,"CMD0 R1 timeout");
    equal(concurrent&&edges>100,1,"independent SD and IOMEM wires in use together");
    d.before_tick=schedule;
    idle_mailboxes(d,spi);
}
void duplex(Driver& d,SpiController& spi) {
    // Independent pending bits: all eight combinations on the wire.
    for(unsigned mask=0;mask<8;++mask) {
        d.reset();
        if(mask&1) send_cpu(d,0x96);
        if(mask&2) spi.exchange(1,0x69);
        if(mask&4) spi.exchange(2,0xd3);
        status(spi,mask);
        tx_flag(d,bool(mask&1));rx_flag(d,bool(mask&2));kbd_flag(d,bool(mask&4));
        if(mask&4) {
            equal(d.read(0xc00d),0xd3,"keyboard byte with strobe");
            spi.exchange(2,0xa4); // pending keyboard blocks a replacement
            equal(d.read(0xc000),0xd3,"keyboard busy retention");
            d.write(0xc01f);
            equal(d.read(0xc000),0x53,"keyboard low seven-bit retention");
        }
        status(spi,mask&3);
        if(mask&1) {
            const auto r=spi.exchange(0);
            equal(r.status,mask&3,"duplex TX status");
            equal(r.data,0x96,"duplex TX byte");
        }
        if(mask&2) consume_rx(d,0x69);
        idle_mailboxes(d,spi);
    }
}
void framing(Driver& d,SpiController& spi) {
    for(unsigned n=0;n<13;++n) {
        send_cpu(d,0x3c);
        spi.exchange(0,0,6,n);
        tx_flag(d,true);
        spi.exchange(1,0xa5,6,n);
        spi.exchange(2,0xd5,6,n);
        rx_flag(d,false);kbd_flag(d,false);
        auto r=spi.exchange(0,0,6,13); // commit on the 13th edge
        equal(r.status,1,"13-edge TX advertised");equal(r.data,0x3c,"13-edge TX");
        tx_flag(d,false);
    }
    for(unsigned n:{13u,14u,15u,28u,42u,64u}) {
        auto r=spi.exchange(1,0x7e,5,n,true);
        equal(r.status,0,"extended frame status");
        consume_rx(d,0x7e);rx_flag(d,false);
        status(spi,0);
    }
    // Hold CS low after the first payload, let the CPU consume it,
    // and continue clocking extra edges. No second request may appear
    // even though the RX mailbox becomes available during that frame.
    spi.start(1,0,12,64);
    while(spi.elapsed()<spi.last_payload_rise()+2*d.half_period()+4)
        d.read(0x0200);
    rx_flag(d,true);
    consume_rx(d,0);
    spi.finish();
    rx_flag(d,false);
    status(spi,0);
    // All non-mailbox selectors, including newly assigned DMA selectors,
    // must preserve legacy mailboxes. Use a non-executing CONTROL write
    // while the CPU runs; DMA read selectors return reset values.
    for(unsigned sel=3;sel<32;++sel) {
        send_cpu(d,0x5a);
        spi.exchange(1,0xa5);spi.exchange(2,0x42);
        auto r=spi.exchange(sel,sel==9?0:0xff,6,14,true);
        equal(r.status,7,"non-mailbox selector status");
        equal(r.data,(sel==15 || sel==16 || sel==20)?0:255,"non-mailbox selector response");
        equal(d.rtl.core_halt_request,0,"non-executing selector halted CPU");
        tx_flag(d,true);rx_flag(d,true);kbd_flag(d,true);
        equal(spi.exchange(0).data,0x5a,"non-mailbox TX corruption");
        consume_rx(d,0xa5);
        equal(d.read(0xc000),0xc2,"non-mailbox keyboard corruption");
        d.write(0xc010);idle_mailboxes(d,spi);
    }
}
void mouse_irq(Driver& d,SpiController& spi) {
    // The system output must gate the SPI level during bootstrap.
    equal(d.rtl.core_irq_n,1,"IRQ idle after reset");
    spi.exchange(19,1);
    equal(d.rtl.core_irq_n,1,"IRQ suppressed during boot");
    d.write(0xc046);
    equal(d.rtl.core_irq_n,0,"IRQ asserted after boot");
    spi.exchange(19,0);
    equal(d.rtl.core_irq_n,1,"IRQ released");
    for(unsigned n=0;n<13;++n) {
        spi.exchange(19,1,6,n);
        equal(d.rtl.core_irq_n,1,"incomplete IRQ frame");
    }
    spi.exchange(19,1);
    equal(d.rtl.core_irq_n,0,"IRQ level held");
    spi.exchange(19,0xff);
    equal(d.rtl.core_irq_n,0,"invalid IRQ payload");
    // IRQ and VBL selectors must leave all three mailboxes intact.
    send_cpu(d,0x5a);
    spi.exchange(1,0xa5); spi.exchange(2,0x42);
    equal(spi.exchange(20).data,0,"initial VBL counter");
    d.rtl.v_blanking=1; d.read(0x0200);
    auto r=spi.exchange(20);
    equal(r.data,1,"VBL edge counter"); equal(r.status,7,"VBL preserves pending flags");
    equal(spi.exchange(20).data,1,"VBL high not counted twice");
    d.rtl.v_blanking=0; d.read(0x0200);
    d.rtl.v_blanking=1; d.read(0x0200);
    equal(spi.exchange(20).data,2,"next VBL edge");
    equal(spi.exchange(19,0).status,7,"IRQ release preserves flags");
    equal(d.rtl.core_irq_n,1,"IRQ released while mailboxes pending");
    equal(spi.exchange(0).data,0x5a,"IRQ/VBL TX unchanged");
    consume_rx(d,0xa5);
    equal(d.read(0xc000),0xc2,"IRQ/VBL keyboard unchanged");
    d.write(0xc010); idle_mailboxes(d,spi);
    spi.exchange(19,1); d.reset();
    equal(d.rtl.core_irq_n,1,"hard reset releases IRQ");
    equal(spi.exchange(20).data,0,"hard reset clears VBL counter");
    // Passive snapshot records actual completed bus cycles, not a
    // mailbox read or mapped DMA. Readout is stable while CPU advances.
    d.write(0xc046);
    equal(spi.exchange(22).data,255,"no debug snapshot before magic");
    spi.exchange(19,1);
    d.rtl.debug_cpu_state=0; // VPB low for the two vector cycles
    const auto vlo=d.read(0xfffe), vhi=d.read(0xffff);
    d.rtl.debug_cpu_state=0x300; // VPB high, simulated CPU bus-error flag
    d.read(0x1234,true);
    // Fill beyond both old 8-bit byte cursor and old trace limit.
    // The vector and opcode cycles precede the marker sequence below.
    for (unsigned i=0;i<210;++i) d.write(uint16_t(0x2000+i),uint8_t(i));
    spi.exchange(21,0xa5);
    std::array<uint8_t,864> snapshot{};
    for(auto& byte:snapshot) byte=spi.exchange(22).data;
    equal(snapshot[0],0xd2,"debug snapshot signature");
    equal(snapshot[1]&3,3,"debug IRQ/error flags");
    equal(snapshot[12],1,"IRQ edge count");
    equal(snapshot[14],0xfe,"vector low address");
    equal(snapshot[15],0xff,"vector high address");
    equal(snapshot[16],vlo,"vector low data");
    equal(snapshot[17],vhi,"vector high data");
    equal(snapshot[18],2,"vector pulls");
    equal(snapshot[20],192,"first trace saturates");
    equal(snapshot[21],16,"recent trace saturates");
    unsigned start=0;
    while (start<16 && (snapshot[32+4*start]!=0 || snapshot[33+4*start]!=0x20))
        ++start;
    if(start==16) throw std::runtime_error("IRQ trace marker not found");
    for(unsigned i=start;i<192;++i) {
        const unsigned pos=32+4*i, marker=i-start;
        equal(snapshot[pos],marker,"first trace marker address low");
        equal(snapshot[pos+1],0x20,"first trace marker address high");
        equal(snapshot[pos+2],marker,"first trace marker data");
        equal(snapshot[pos+3]&1,0,"first trace marker write");
    }
    for(unsigned i=0;i<16;++i) {
        const unsigned pos=800+4*i, marker=194+i;
        equal(snapshot[pos],marker,"recent trace marker address low");
        equal(snapshot[pos+1],0x20,"recent trace marker address high");
        equal(snapshot[pos+2],marker,"recent trace marker data");
    }
    // Snapshot must remain stable even as SPI clocks additional bus
    // accesses; starting a new snapshot after IRQ release changes flags.
    spi.exchange(19,0);
    spi.exchange(21,0xa5);
    equal(spi.exchange(22).data,0xd2,"second snapshot signature");
    equal(spi.exchange(22).data&1,0,"second snapshot sees IRQ released");
}
void publish_edges(Driver& d,SpiController& spi) {
    const unsigned half=d.half_period(), period=2*half;
    // Position the thirteenth SCLK rising edge from four master edges
    // before to four after a CPU falling enable. Allow the two sync
    // stages, then require publication strictly after that commit edge.
    // Cover incoming data AND outgoing acknowledgement.
    for(unsigned direction=0;direction<2;++direction) {
        for(int skew=-4;skew<=4;++skew) {
            d.reset();
            if(direction) send_cpu(d,0x6b);
            spi.start(direction?0:1,0x9c,6);
            const size_t base=spi.last_payload_rise();
            // Rebuild before any pin event has occurred.
            spi.hold(true,false);
            const unsigned desired=unsigned(int(half)+skew);
            const unsigned offset=(desired+period-unsigned(base%period))%period;
            spi.start(direction?0:1,0x9c,6,14,offset);
            const uint64_t origin=d.cycles;
            const uint64_t commit=spi.last_payload_rise()+2;
            uint64_t publish=half;
            while(publish<=commit) publish+=period;
            // Every real CPU cycle reads the appropriate pending flag.
            // The first rise after publication must observe the new state.
            do {
                const uint64_t rise=d.cycles-origin;
                const bool pending=direction ? rise<=publish : rise>publish;
                equal(d.read(direction?0xc0f1:0xc0f3),pending?128:0,
                      "pending publication at CPU falling edge");
            } while(spi.busy() || d.cycles-origin<=publish+period);
            spi.finish();
            if(direction) tx_flag(d,false);
            else consume_rx(d,0x9c);
            status(spi,0);
        }
    }
    // An empty status snapshot cannot authorize a command that appeared
    // after the five CS-high clocks, even if the byte is ready at bit five.
    spi.start(0,0,32);
    while(spi.elapsed()<spi.preamble_end()) d.read(0x0200);
    send_cpu(d,0xb7);
    auto r=spi.finish();
    equal(r.status,0,"late TX status snapshot");
    equal(r.data,255,"late TX must wait");
    tx_flag(d,true);
    r=spi.exchange(0);
    equal(r.status,1,"next snapshot sees TX");equal(r.data,0xb7,"late TX next frame");
}
void reset_frames(Driver& d,SpiController& spi) {
    for(bool stopped_high:{false,true}) {
        send_cpu(d,0xe1);spi.exchange(1,0xb2);spi.exchange(2,0x34);
        // Reset partway through a selected frame, with external SCLK
        // frozen high or low. Driver reset runs master clocks regardless.
        spi.start(1,0x8f,12);
        d.read(0x0200);
        while(spi.elapsed()<spi.preamble_end()+30) d.read(0x0200);
        spi.hold(false,stopped_high);
        d.reset();
        // No CS-high idle interval or new falling edge yet.
        spi.start(1,0xaa,6,14,0,false);
        spi.finish();
        idle_mailboxes(d,spi);
        spi.exchange(1,0x5d);consume_rx(d,0x5d);
        send_cpu(d,0xc3);equal(spi.exchange(0).data,0xc3,"reset TX recovery");
        spi.exchange(2,0x77);equal(d.read(0xc000),0xf7,"reset keyboard recovery");
        d.write(0xc010);idle_mailboxes(d,spi);
    }
}
void mixed(Driver& d,SpiController& spi) {
    uint32_t seed=0x5eeda113u;
    auto next=[&](){seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;};
    bool tx=false,rx=false,kbd=false;
    unsigned txdata=0,rxdata=0,kdata=0,last=0;
    for(unsigned i=0;i<4096;++i) {
        const auto v=next();
        const unsigned byte=(v>>8)&255;
        const unsigned mask=(tx?1:0)|(rx?2:0)|(kbd?4:0);
        switch(v%10) {
        case 0: send_cpu(d,byte);if(!tx){tx=true;txdata=byte;}break;
        case 1: {
            auto r=spi.exchange(0,0,4+v%17,14,true);
            equal(r.status,mask,"mixed TX status");
            equal(r.data,tx?txdata:255,"mixed TX data");tx=false;break;
        }
        case 2: {
            auto r=spi.exchange(1,uint8_t(byte),4+v%17,14,true);
            equal(r.status,mask,"mixed RX status");
            if(!rx){rx=true;rxdata=byte;}break;
        }
        case 3: consume_rx(d,rx?rxdata:0);rx=false;break;
        case 4: {
            auto r=spi.exchange(2,uint8_t(byte),4+v%17,14,true);
            equal(r.status,mask,"mixed KBD status");
            if(!kbd){kbd=true;kdata=byte&127;}break;
        }
        case 5: equal(d.read(uint16_t(0xc000 + (v&15))),kbd?(128|kdata):last,
                      "mixed keyboard read");if(kbd)last=kdata;break;
        case 6: d.write(uint16_t(0xc010 + (v&15)));if(kbd)last=kdata;kbd=false;break;
        case 7: status(spi,mask);break;
        case 8: d.write(uint16_t(0x2000 + (v&4095)),uint8_t(byte));break;
        case 9: d.read(uint16_t(0x2000 + (v&4095)),bool(v&16));break;
        }
        if(kbd) last=kdata; // CPU cycles have sampled the published payload
        equal(d.read(0xc0f1),tx?128:0,"mixed CPU TX flag");
        equal(d.read(0xc0f3),rx?128:0,"mixed CPU RX flag");
        kbd_flag(d,kbd);
        if(i%512==511) {
            d.verify_memory();d.reset();
            tx=rx=kbd=false;last=0;
        }
    }
}
}
bool is_phase3(const std::string& name) {
    return name=="spi_tx_bytes" || name=="spi_rx_bytes" || name=="spi_duplex" ||
           name=="spi_framing" || name=="spi_publish_edges" ||
           name=="spi_reset_frames" || name=="spi_mixed" || name=="sd_iomem" || name=="mouse_irq";
}
void run_phase3(Driver& d,const std::string& name) {
    SpiController spi(d);
    if(name=="spi_tx_bytes") tx_bytes(d,spi);
    else if(name=="spi_rx_bytes") rx_bytes(d,spi);
    else if(name=="spi_duplex") duplex(d,spi);
    else if(name=="spi_framing") framing(d,spi);
    else if(name=="spi_publish_edges") publish_edges(d,spi);
    else if(name=="spi_reset_frames") reset_frames(d,spi);
    else if(name=="spi_mixed") mixed(d,spi);
    else if(name=="sd_iomem") sd_iomem(d,spi);
    else if(name=="mouse_irq") mouse_irq(d,spi);
    else throw std::runtime_error("unknown Phase 3 scenario");
}
