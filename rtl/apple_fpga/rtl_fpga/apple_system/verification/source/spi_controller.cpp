#include "spi_controller.h"
#include "cpu_bus.h"
#include <stdexcept>

SpiController::SpiController(Driver& driver):d(driver) {
    if(d.before_tick) throw std::runtime_error("SPI scheduler already attached");
    d.before_tick=[this]{step();};
}
SpiController::~SpiController() {d.before_tick={};}
void SpiController::step() {
    if(!busy()) {
        d.rtl.spi_cs=idle_cs; d.rtl.spi_clk=idle_clock; d.rtl.spi_mosi=0;
        return;
    }
    const auto p=schedule[pos++];
    // Sample the settled MISO value before the next rising SCLK edge.
    if(p.sample) {
        const unsigned bit=d.rtl.spi_miso?1:0;
        if(reply.samples<5) reply.status=(reply.status<<1)|bit;
        else if(reply.samples<13) reply.data=uint8_t((reply.data<<1)|bit);
        ++reply.samples;
    }
    d.rtl.spi_cs=p.cs; d.rtl.spi_clk=p.clock; d.rtl.spi_mosi=p.mosi;
}
void SpiController::hold(bool cs,bool clock) {
    schedule.clear();pos=0;reply={};
    idle_cs=cs;idle_clock=clock;
}
void SpiController::start(unsigned selector,uint8_t payload,unsigned half,
                          unsigned edges,unsigned offset,bool preamble,bool jitter) {
    if(busy() || half<4 || selector>31 || edges>64)
        throw std::runtime_error("invalid SPI frame request");
    schedule.clear();pos=0;reply={};preamble_end_edge=0;payload_rise_edge=0;
    const auto append=[&](unsigned n,bool cs,bool clk,bool mosi,bool sample=false) {
        for(unsigned i=0;i<n;++i) schedule.push_back({cs,clk,mosi,sample&&i==0});
    };
    append(offset,idle_cs,idle_clock,false);
    if(preamble) {
        append(half,true,false,false);
        for(unsigned i=0;i<5;++i) {
            append(half,true,false,false);
            append(half,true,true,false);
        }
        append(half,true,false,false);
    }
    preamble_end_edge=schedule.size();
    append(half,false,false,false); // CS setup before first rising edge
    const unsigned word=(selector<<8)|payload;
    for(unsigned bit=0;bit<edges;++bit) {
        // Bits beyond the historical trailing edge deliberately repeat the
        // pattern: a wrapping bit counter must not interpret them anew.
        const unsigned index=bit%14;
        const bool mosi=index<13 ? bool(word & (1u<<(12-index))) : false;
        const unsigned lo=half+(jitter?bit%3:0);
        const unsigned hi=half+(jitter?(bit+1)%3:0);
        append(lo,false,false,mosi);
        if(bit==12) payload_rise_edge=schedule.size();
        append(hi,false,true,mosi,true);
    }
    append(half,false,false,false);
    append(half,true,false,false);
    idle_cs=true;idle_clock=false;
}
SpiReply SpiController::finish() {
    while(busy()) d.read(0x0200); // run the real CPU phase cadence
    // A frame may complete in CPU low or on the last falling edge.
    // Allow publication and acknowledgement synchronization, no shortcuts.
    d.read(0x0200);
    return reply;
}
SpiReply SpiController::exchange(unsigned selector,uint8_t payload,unsigned half,
                                 unsigned edges,bool jitter) {
    start(selector,payload,half,edges,0,true,jitter);
    return finish();
}
