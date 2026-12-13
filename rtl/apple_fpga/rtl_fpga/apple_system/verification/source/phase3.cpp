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
    for(unsigned mirror=0;mirror<4;++mirror)
        equal(d.read(uint16_t(0xc0f1 + 4*mirror)),pending?128:0,"CPU TX busy");
}
void rx_flag(Driver& d,bool pending) {
    for(unsigned mirror=0;mirror<4;++mirror)
        equal(d.read(uint16_t(0xc0f3 + 4*mirror)),pending?128:0,"CPU RX ready");
}
void kbd_flag(Driver& d,bool pending) {
    equal(d.read(0xc010),pending?128:0,"keyboard strobe");
}
void send_cpu(Driver& d,unsigned value,unsigned mirror=0) {
    d.write(uint16_t(0xc0f1 + 4*mirror),uint8_t(value));
}
void consume_rx(Driver& d,unsigned value,unsigned mirror=0) {
    equal(d.read(uint16_t(0xc0f2 + 4*mirror)),value,"CPU RX payload");
}
void idle_mailboxes(Driver& d,SpiController& spi) {
    tx_flag(d,false);rx_flag(d,false);kbd_flag(d,false);status(spi,0);
}
void tx_bytes(Driver& d,SpiController& spi) {
    for(unsigned v=0;v<256;++v) {
        send_cpu(d,v,v%4);
        tx_flag(d,true);
        // Writes to an occupied mailbox, all four address mirrors,
        // must not replace the byte promised to the controller.
        for(unsigned m=0;m<4;++m) send_cpu(d,v^255,m);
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
        for(unsigned m=0;m<4;++m) {
            d.write(uint16_t(0xc0f2 + 4*m),0x35);
            d.write(uint16_t(0xc0f3 + 4*m),0x9a);
            d.write(uint16_t(0xc0f0 + 4*m),0xff);
            equal(d.read(uint16_t(0xc0f0 + 4*m)),0,"unclaimed F0 mirror");
        }
        rx_flag(d,true);consume_rx(d,v,v%4);rx_flag(d,false);
        consume_rx(d,0,(v+1)%4);
        status(spi,0);
    }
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
        equal(r.data,(sel==15 || sel==16)?0:255,"non-mailbox selector response");
        equal(d.rtl.core_halt_request,0,"non-executing selector halted CPU");
        tx_flag(d,true);rx_flag(d,true);kbd_flag(d,true);
        equal(spi.exchange(0).data,0x5a,"non-mailbox TX corruption");
        consume_rx(d,0xa5);
        equal(d.read(0xc000),0xc2,"non-mailbox keyboard corruption");
        d.write(0xc010);idle_mailboxes(d,spi);
    }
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
        const unsigned byte=(v>>8)&255, mirror=(v>>16)&3;
        const unsigned mask=(tx?1:0)|(rx?2:0)|(kbd?4:0);
        switch(v%10) {
        case 0: send_cpu(d,byte,mirror);if(!tx){tx=true;txdata=byte;}break;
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
        case 3: consume_rx(d,rx?rxdata:0,mirror);rx=false;break;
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
           name=="spi_reset_frames" || name=="spi_mixed";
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
    else throw std::runtime_error("unknown Phase 3 scenario");
}
