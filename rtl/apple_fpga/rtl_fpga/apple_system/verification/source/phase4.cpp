#include "phase4.h"
#include "cpu_bus.h"
#include "spi_controller.h"
#include <array>
#include <cstdint>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
using Values=std::array<unsigned,4>;
constexpr std::array<unsigned,4> selectors{3,4,6,7};
constexpr Values defaults{128,200,70,90};
constexpr unsigned last_sample=13*255+2;

void equal(unsigned actual,unsigned expected,const std::string& label) {
    if(actual!=expected) {
        std::ostringstream s;
        s<<label<<" expected $"<<std::hex<<expected<<" got $"<<actual;
        throw std::runtime_error(s.str());
    }
}
void expect_idle_spi(SpiController& spi,unsigned pending=0) {
    auto r=spi.exchange(5);
    equal(r.status,pending,"SPI status");
    equal(r.data,255,"SPI poll reply");
}
void set_values(SpiController& spi,const Values& v,unsigned half=6) {
    for(unsigned channel=0;channel<4;++channel) {
        auto r=spi.exchange(selectors[channel],uint8_t(v[channel]),half,14,true);
        equal(r.status,0,"paddle command status");
        equal(r.data,255,"paddle command reply");
    }
}
void idle_paddles(Driver& d) {
    for(unsigned channel=0;channel<4;++channel) {
        equal(d.read(uint16_t(0xc064 + channel)),0,"idle paddle");
        equal(d.read(uint16_t(0xc06c + channel)),0,"idle paddle mirror");
    }
}
void keyboard_values(Driver& d,SpiController& spi) {
    equal(d.read(0xc000),0,"reset keyboard data");
    for(unsigned v=0;v<256;++v) {
        auto r=spi.exchange(2,uint8_t(v),4+v%17,14,bool(v&1));
        equal(r.status,0,"keyboard available before frame");
        equal(r.data,255,"keyboard response");
        const unsigned key=v&127;
        // The controller's bit 7 is not the keyboard strobe; the RTL owns D7.
        for(unsigned mirror=0;mirror<16;++mirror)
            equal(d.read(uint16_t(0xc000 + mirror)),128|key,"keyboard data mirror");
        // Read the entire soft-switch window without consuming the strobe.
        for(unsigned off=1;off<16;++off)
            equal(d.read(uint16_t(0xc010 + off))&127,key,"status read keycode");
        equal(d.read(0xc000),128|key,"status reads cannot consume keyboard");
        r=spi.exchange(2,uint8_t(v^127),6);
        equal(r.status,4,"occupied keyboard advertised");
        equal(d.read(0xc000),128|key,"keyboard overwrite rejected");
        // Test every write alias and the canonical read-clear path.
        // Independent AKD updates never consume or post a byte.
        equal(spi.exchange(18,1).status,4,"AKD press while pending");
        if(v<128) d.write(uint16_t(0xc010 + (v%16)),uint8_t(v^255));
        else equal(d.read(0xc010),128|key,"AKD read consumes strobe");
        equal(d.read(0xc000),key,"keyboard strobe clear");
        equal(d.read(0xc010),128|key,"AKD remains asserted after clear");
        equal(spi.exchange(18,0).status,0,"AKD release without pending");
        equal(d.read(0xc010),key,"AKD release retains keycode");
        for(unsigned mirror=0;mirror<16;++mirror)
            equal(d.read(uint16_t(0xc000 + mirror)),key,"retained keyboard mirror");
        for(unsigned off=1;off<16;++off)
            equal(d.read(uint16_t(0xc010 + off))&127,key,"retained status keycode");
        expect_idle_spi(spi);
    }
    spi.exchange(18,1);
    spi.exchange(2,0x0b);
    spi.exchange(18,0);
    equal(d.read(0xc000),0x8b,"release cannot clear strobe");
    equal(d.read(0xc010),0x0b,"released key remains latched");
    equal(d.read(0xc000),0x0b,"released C010 read clears strobe");
    for(unsigned n=0;n<13;++n) {
        spi.exchange(18,1,6,n);
        equal(d.read(0xc010),0x0b,"aborted AKD frame ignored");
    }
    spi.exchange(18,0xff);
    equal(d.read(0xc010),0x0b,"invalid AKD payload ignored");
    spi.exchange(18,1);
    d.reset();equal(d.read(0xc000),0,"reset clears retained key");
    equal(d.read(0xc010),0,"reset clears keyboard strobe");
}
void buttons(Driver& d,SpiController& spi) {
    for(unsigned byte=0;byte<256;++byte) {
        auto r=spi.exchange(8,uint8_t(byte),4+byte%17,14,true);
        equal(r.status,0,"button command status");equal(r.data,255,"button command reply");
        for(unsigned bit=0;bit<3;++bit) {
            unsigned want=(byte&(1u<<bit))?128:0;
            const auto a=uint16_t(0xc061 + bit), mirror=uint16_t(a+8);
            equal(d.read(a),want,"button status");
            equal(d.read(mirror),want,"button status mirror");
            d.write(a,0);d.write(mirror,255);
            equal(d.read(a),want,"CPU write must not change button");
        }
        // Changing cassette input cannot contaminate button readback.
        d.rtl.CAS_IN=byte&1;
        equal(d.read(0xc060),(byte&1)?128:0,"cassette input");
        equal(d.read(0xc068),(byte&1)?128:0,"cassette mirror");
    }
    // Incomplete frames must not change any of the three bits.
    for(unsigned n=0;n<13;++n) {
        spi.exchange(8,0,6,n);
        for(unsigned bit=0;bit<3;++bit)
            equal(d.read(uint16_t(0xc061 + bit)),128,"aborted button frame");
    }
    d.reset();
    for(unsigned bit=0;bit<3;++bit)
        equal(d.read(uint16_t(0xc061 + bit)),0,"reset button");
}
void publication(Driver& d,SpiController& spi) {
    // Match the public CPU read aperture against an independently scheduled
    // 13th SCLK edge. The synchronizer delays the command by two master
    // edges; a command committed on the falling edge publishes next fall.
    const unsigned half=d.half_period(),period=2*half;
    for(unsigned kind=0;kind<3;++kind) for(int skew=-4;skew<=4;++skew) {
        d.reset();
        const unsigned selector=kind==2?18:kind?8:2;
        const uint8_t payload=kind==2?1:kind?7:0x65;
        spi.start(selector,payload,6);
        const size_t base=spi.last_payload_rise();
        spi.hold(true,false);
        const unsigned desired=unsigned(int(half)+skew);
        const unsigned offset=(desired+period-unsigned(base%period))%period;
        spi.start(selector,payload,6,14,offset);
        const uint64_t origin=d.cycles;
        const uint64_t commit=spi.last_payload_rise()+2;
        uint64_t publish=half;
        while(publish<=commit) publish+=period;
        do {
            const uint64_t rise=d.cycles-origin;
            const unsigned want=rise>publish ? (kind?128:0xe5) : 0;
            // Driver also asserts data retention on each master edge.
            equal(d.read(kind==2?0xc010:kind?0xc061:0xc000),want,"peripheral publication");
        } while(spi.busy() || d.cycles-origin<=publish+period);
        spi.finish();
        if(kind==2) {
            equal(d.read(0xc010),128,"published AKD");
            equal(d.read(0xc000),0,"AKD must not post strobe");
        } else if(kind) {
            for(unsigned bit=0;bit<3;++bit)
                equal(d.read(uint16_t(0xc061 + bit)),128,"published buttons");
        } else {
            equal(d.read(0xc010),0x65,"published keyboard, AKD low");
            equal(d.read(0xc000),0x65,"keyboard retained after clear");
        }
        expect_idle_spi(spi);
    }
}
uint64_t trigger(Driver& d,Request r={0xc070,true,0,false}) {
    const auto origin=d.cycles;
    d.access(r);
    return origin;
}
unsigned paddle_elapsed(const Driver& d,uint64_t origin) {
    const unsigned period=2*d.half_period();
    if(d.cycles<origin || (d.cycles-origin)%period)
        throw std::runtime_error("paddle driver lost CPU phase alignment");
    return unsigned((d.cycles-origin)/period);
}
unsigned last_high(unsigned value) {return 13*value+1;}
void sample(Driver& d,uint64_t origin,const Values& v,unsigned channel,bool mirror) {
    const unsigned elapsed=paddle_elapsed(d,origin);
    const unsigned expected=elapsed<=last_high(v[channel])?128:0;
    const unsigned a=(mirror?0xc06c:0xc064)+channel;
    unsigned actual=d.read(uint16_t(a));
    if(actual!=expected) {
        std::ostringstream s;
        s<<"paddle "<<channel<<" value "<<v[channel]<<" CPU cycle "<<elapsed
         <<" address $"<<std::hex<<a<<" expected $"<<expected<<" got $"<<actual;
        throw std::runtime_error(s.str());
    }
}
// Four independent exact transition checks, not just approximate polling.
// Matrix values are spaced apart, so the before/after sample for each
// channel can be placed at its exact CPU rise without conflicting reads.
void measure(Driver& d,uint64_t origin,const Values& v,bool exact,bool mirrors=false) {
    std::array<unsigned,4> high_seen{},low_seen{};
    while(paddle_elapsed(d,origin)<=last_sample) {
        const unsigned elapsed=paddle_elapsed(d,origin);
        unsigned channel=elapsed%4;
        if(exact) {
            for(unsigned c=0;c<4;++c)
                if(elapsed==last_high(v[c]) || elapsed==last_high(v[c])+1) {
                    channel=c;
                    break;
                }
        }
        if(elapsed==last_high(v[channel])) ++high_seen[channel];
        if(elapsed==last_high(v[channel])+1) ++low_seen[channel];
        sample(d,origin,v,channel,mirrors ^ bool(elapsed&1));
    }
    if(exact) for(unsigned c=0;c<4;++c) {
        equal(high_seen[c],1,"exact last-high sample");
        equal(low_seen[c],1,"exact first-low sample");
    }
    idle_paddles(d);
}
void paddle_matrix(Driver& d,SpiController& spi,unsigned group) {
    for(unsigned value=64*group;value<64*group+64;++value) {
        // Across four groups every value appears once on each channel.
        // Rotating by 64 also guarantees non-overlapping transition pairs.
        const Values v{value,(value+64)%256,(value+128)%256,(value+192)%256};
        set_values(spi,v,4+value%13);
        idle_paddles(d);
        const auto origin=trigger(d,{0xc070,bool(value&1),uint8_t(value),false});
        measure(d,origin,v,true,bool(value&2));
    }
}
void paddle_triggers(Driver& d,SpiController& spi) {
    idle_paddles(d);
    // Reset defaults are observable through the same public paddle reads.
    auto origin=trigger(d);
    measure(d,origin,defaults,true);
    const Values v{0,1,2,255};
    set_values(spi,v);
    for(unsigned a=0xc070;a<=0xc07f;++a) {
        if(a==0xc070 || a==0xc073) continue;
        d.read(uint16_t(a));d.write(uint16_t(a),0x0f);idle_paddles(d);
    }
    d.read(0xc073);idle_paddles(d);
    // A C073 write both selects AUX and triggers the paddle timer.
    origin=trigger(d,{0xc073,false,0x0e,false});
    // Check C073 mapping with Phase 1's reference while timer runs.
    d.write(0xc003);d.write(0xc005);
    d.write(0x0200,0x71);equal(d.read(0x0200),0x71,"C073 MMU side effect");
    measure(d,origin,v,false);
    // Simultaneous equal values and repeated triggers during CHARGE.
    const Values same{17,17,17,17};
    set_values(spi,same);
    origin=trigger(d,{0xc070,false,0,false});
    for(unsigned i=0;i<10;++i) {
        d.read(0xc070);d.write(0xc073,0x0e);
    }
    measure(d,origin,same,false);
    // A selected address held across multiple valid cycles must not
    // retrigger at completion. Release by changing the CPU address.
    const Values max{255,255,255,255};
    set_values(spi,max);
    origin=trigger(d);
    while(paddle_elapsed(d,origin)<=last_sample+20) d.read(0xc070);
    idle_paddles(d);
    origin=trigger(d);
    measure(d,origin,max,false);
}
void paddle_snapshot(Driver& d,SpiController& spi) {
    const Values first{32,96,160,224},second{192,128,64,0};
    set_values(spi,first);
    const auto origin=trigger(d);
    // Keep sampling a live paddle while a wire frame is in progress.
    // No timing pause is introduced by SPI; CPU phases keep advancing.
    for(unsigned channel=0;channel<4;++channel) {
        spi.start(selectors[channel],uint8_t(second[channel]),12,14,channel,true,true);
        while(spi.busy()) sample(d,origin,first,channel,false);
        // finish() advances a benign CPU cycle for publication.
        spi.finish();
    }
    // Old snapshot must survive all four updates. A complete fresh
    // measurement picks up the new values, including zero.
    measure(d,origin,first,true);
    auto next=trigger(d);
    measure(d,next,second,true);
    // Aborted updates must leave the previously published values intact.
    for(unsigned channel=0;channel<4;++channel)
        spi.exchange(selectors[channel],uint8_t(first[channel]),6,12);
    next=trigger(d);
    measure(d,next,second,true);
}
void paddle_reset(Driver& d,SpiController& spi) {
    const Values v{64,128,192,255};
    for(unsigned reset_at:{1u,42u,13u*128u+1u,13u*255u+1u}) {
        set_values(spi,v);
        const auto origin=trigger(d);
        while(paddle_elapsed(d,origin)<reset_at) {
            const auto channel=paddle_elapsed(d,origin)%4;
            sample(d,origin,v,channel,false);
        }
        d.reset(false);
        auto& r=d.rtl;
        r.core_addr=0xc070;r.core_rw=1;r.cpu_rise_ce=1;d.tick();r.cpu_rise_ce=0;
        equal(r.core_done,0,"not-ready paddle trigger");
        r.cpu_ready=1;r.cpu_fall_ce=1;d.tick();r.cpu_fall_ce=0;
        idle_paddles(d);
        // Reset restores both SPI staging and the paddle timer. Check all
        // four default deadlines, then run a new externally loaded sweep.
        auto next=trigger(d);
        measure(d,next,defaults,true);
    }
}
}
bool is_phase4(const std::string& name) {
    return name=="keyboard_values" || name=="joystick_buttons" ||
           name=="peripheral_publish" || name=="paddle_triggers" ||
           name=="paddle_snapshot" || name=="paddle_reset" ||
           (name.size()==8 && name.substr(0,7)=="paddle_" && name[7]>='0' && name[7]<='3');
}
void run_phase4(Driver& d,const std::string& name) {
    SpiController spi(d);
    if(name=="keyboard_values") keyboard_values(d,spi);
    else if(name=="joystick_buttons") buttons(d,spi);
    else if(name=="peripheral_publish") publication(d,spi);
    else if(name=="paddle_triggers") paddle_triggers(d,spi);
    else if(name=="paddle_snapshot") paddle_snapshot(d,spi);
    else if(name=="paddle_reset") paddle_reset(d,spi);
    else if(name.size()==8 && name.substr(0,7)=="paddle_" && name[7]>='0' && name[7]<='3')
        paddle_matrix(d,spi,unsigned(name[7]-'0'));
    else throw std::runtime_error("unknown Phase 4 scenario");
}
