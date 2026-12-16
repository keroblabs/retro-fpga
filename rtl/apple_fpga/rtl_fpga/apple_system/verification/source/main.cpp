#include "cpu_bus.h"
#include "phase2.h"
#include "phase3.h"
#include "phase4.h"
#include "phase5.h"
#include "phase6b.h"
#include "verilated.h"
#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool ok,const char* why) { if(!ok) throw std::runtime_error(why); }
void mode(Driver& d,unsigned m) {
    d.write(0xc002+((m>>0)&1)); // RAMRD
    d.write(0xc004+((m>>1)&1)); // RAMWR
    d.write(0xc008+((m>>2)&1)); // ALTZP
    d.write(0xc000+((m>>3)&1)); // 80STORE
    d.read(0xc054+((m>>4)&1));  // PAGE2
    d.read(0xc056+((m>>5)&1));  // HIRES
}
void status(Driver& d) {
    for(auto a:{0xc011,0xc012,0xc013,0xc014,0xc015,0xc016,0xc017,0xc018,0xc01c,0xc01d})
        d.read(uint16_t(a));
}
constexpr std::array<uint16_t,20> probes{
    0,1,0xff,0x100,0x1ff,0x200,0x3ff,0x400,0x7ff,0x800,
    0x1fff,0x2000,0x3fff,0x4000,0xbffe,0xbfff,0xd000,0xdfff,0xe000,0xffff
};
void probe(Driver& d,unsigned salt=0) {
    for(auto a:probes) {
        d.read(a,(a&1)!=0);
        d.write(a,uint8_t(a+salt));
        d.read(a,(a&1)==0);
    }
}
void ram_matrix(Driver& d,unsigned group) {
    d.write(0xc046);
    for(unsigned m=group*8;m<group*8+8;++m) {
        mode(d,m);
        d.write(0xc073,uint8_t(0xa0+(m%15)));
        status(d);
        for(unsigned a=0;a<0xc000;++a) {
            d.access({uint16_t(a),true,0,bool(a&1)});
            d.write(uint16_t(a),uint8_t((a>>8)^a^m));
            d.access({uint16_t(a),true,0,!bool(a&1)});
        }
        d.verify_memory();
    }
}
void address_space(Driver& d) {
    // Each sweep starts at a known state; C0xx and Cx side effects are
    // applied in sequence by the oracle. No forced internal switches.
    for(unsigned p=0;p<4;++p) {
        d.reset();
        if(p&1) d.write(0xc046);
        mode(d,(p&2)?63:0);
        d.write(0xc073,uint8_t(p==3?15:7));
        for(unsigned a=0;a<65536;++a) d.read(uint16_t(a),bool(a&1));
        for(unsigned a=65536;a>0;--a)
            d.write(uint16_t(a-1),uint8_t((a-1)^(a>>8)^p));
        d.verify_memory();
    }
}
void aux_banks(Driver& d) {
    for(unsigned boot=0;boot<2;++boot) {
        d.reset();
        if(!boot) d.write(0xc046);
        mode(d,7);
        for(unsigned v=0;v<256;++v) {
            d.write(0xc073,uint8_t(v));
            d.access({0xc073,true,uint8_t(v^0xff),false}); // must not change selector
            probe(d,v);
        }
        // Distinct sentinels across every independently usable bank.
        for(unsigned b=0;b<(boot?16u:15u);++b) {
            d.write(0xc073,uint8_t(b));
            d.write(0x9000,uint8_t(0x40+b));
        }
        for(unsigned b=0;b<(boot?16u:15u);++b) {
            d.write(0xc073,uint8_t(b));
            require(d.read(0x9000)==0x40+b,"AUX sentinel alias");
        }
        if(!boot) {
            d.write(0xc073,15);
            require(d.read(0x9000)==0x40,"post-boot AUX15 must alias AUX0");
        }
    }
}
void language_card(Driver& d) {
    d.write(0xc046);
    // All pairs of mirrored LC switches and both bus directions.
    for(unsigned a=0;a<32;++a) for(unsigned b=0;b<32;++b) {
        mode(d,(a&1)?7:0);
        d.write(0xc073,uint8_t((a+b)%15));
        d.read(0xc082);
        auto command=[&](unsigned x) {
            d.access({uint16_t(0xc080+(x%16)),x<16,0,false});
        };
        command(a); status(d);
        d.write(0xd321,uint8_t(a)); d.read(0xd321);
        command(b); status(d);
        for(auto addr:{0xd000,0xdfff,0xe000,0xffff}) {
            d.write(uint16_t(addr),uint8_t(b)); d.read(uint16_t(addr));
        }
    }
    // Every language-card byte in both D-page banks, read/write modes,
    // MAIN and AUX14. Bank select does not alter E000-FFFF.
    for(unsigned aux:{0u,1u}) for(unsigned bank:{0u,1u}) {
        mode(d,aux?7:0); d.write(0xc073,14);
        const uint16_t sw=bank?0xc083:0xc08b;
        d.read(0xc082); d.read(sw); d.read(sw);
        for(unsigned a=0xd000;a<65536;++a) {
            d.write(uint16_t(a),uint8_t(a^(a>>8)^bank^aux));
            d.read(uint16_t(a));
        }
    }
}
void slot_rom(Driver& d) {
    d.write(0xc046);
    for(unsigned flags=0;flags<4;++flags) {
        d.write(0xc006+(flags&1)); d.write(0xc00a+((flags>>1)&1));
        status(d);
        d.read(0xcfff); d.read(0xc800);
        for(unsigned s=1;s<=7;++s) {
            const unsigned start=0xc000+s*256;
            for(unsigned a=start;a<start+256;++a) {
                d.read(uint16_t(a),true); d.write(uint16_t(a),0x81);
            }
            for(unsigned a=0xc800;a<=0xcfff;++a) d.read(uint16_t(a),bool(a&1));
            d.read(0xc800); // release must have taken effect
            d.write(uint16_t(start),0);
            d.read(0xc800);
            d.write(0xcfff,0);
            d.read(0xc800);
        }
    }
}
void boot_protection(Driver& d) {
    d.read(boot_prom::base-1,true); // below the overlay: still backing ROM
    for(unsigned i=0;i<d.boot_rom.size();++i)
        require(d.read(uint16_t(boot_prom::base+i),true)==d.boot_rom[i],"PROM byte mismatch");
    mode(d,7); d.write(0xc073,15);
    // Exercise actual boot-write paths, including both D-page halves.
    for(unsigned a=0;a<0xc000;++a) d.write(uint16_t(a),uint8_t(a^(a>>8)));
    for(auto sw:{0xc081,0xc089}) {
        d.read(0xc082); d.read(uint16_t(sw)); d.read(uint16_t(sw));
        for(unsigned a=0xd000;a<=0xffff;++a)
            d.write(uint16_t(a),uint8_t(a^sw^(a>>8)));
    }
    d.verify_memory();
    const auto& bytes=d.memory.bytes();
    const std::vector<uint8_t> snapshot(bytes.begin()+0x100000,bytes.end());
    d.read(0xc046); // read must not disable overlay
    require(d.read(boot_prom::base)==d.boot_rom.front(),"C046 read disabled boot");
    d.write(0xc046); // deliberately leave C073=15, RAMWR and ALTZP enabled
    for(unsigned a=0;a<0xc000;++a) d.write(uint16_t(a),0x5a);
    for(auto sw:{0xc081,0xc089}) {
        d.read(0xc082); d.read(uint16_t(sw)); d.read(uint16_t(sw));
        for(unsigned a=0xd000;a<=0xffff;++a) d.write(uint16_t(a),0x39);
    }
    for(unsigned a=0xc100;a<0xd000;++a) d.write(uint16_t(a),0x19);
    require(std::equal(snapshot.begin(),snapshot.end(),bytes.begin()+0x100000),
            "protected ROM modified after C046");
    d.read(0xc082);
    for(unsigned a=0xd000;a<=0xffff;++a) d.read(uint16_t(a),true);
    d.reset(); d.read(0xfffc,true); mode(d,7); d.write(0xc073,15);
    d.write(0x1234,0xab); d.read(0x1234);
}
void bus_timing(Driver& d) {
    // Full clock profiles; sweep each legal memory completion edge in the
    // high phase. Include invalid early read response and deselected response.
    for(unsigned delay=1;delay<d.half_period();++delay) {
        d.access({0x1234,false,uint8_t(delay),false},delay);
        d.access({0x1234,true,0,true},delay,true);
        d.access({0xfffc,true,0,true});
        d.read(0xc013);
        d.write(0xc073,uint8_t(delay));
        d.read(0x1234);
    }
    // Reset while a memory request is pending; a late response must not
    // leak into a local/boot transaction or assert a spurious completion.
    auto& r=d.rtl;
    r.core_addr=0x1234; r.core_rw=1; r.cpu_rise_ce=1; d.tick();
    require(!r.core_done&&!r.core_rdata_valid,"early pending read");
    d.reset(false);
    r.cpu_done=1; r.cpu_rdata_valid=1; r.cpu_rdata=0x99; d.tick();
    require(!r.core_done&&!r.core_rdata_valid,"stale completion after reset");
    r.cpu_done=0; r.cpu_rdata_valid=0;
    // An initial partial fall when ready rises must not mutate C073.
    r.core_addr=0xc073; r.core_rw=0; r.core_wdata=15; r.cpu_ready=1;
    r.cpu_fall_ce=1; d.tick(); r.cpu_fall_ce=0;
    mode(d,7); d.write(0x0200,0x66); d.read(0x0200);
    d.read(0xfffc,true);
    d.write(0xc046); d.read(0xfffc,true);
}
}
int main(int argc,char** argv) {
    if(argc!=2) {std::cerr<<"usage: system_tests CASE\n";return 2;}
    const std::string name=argv[1];
    try {
        Verilated::threadContextp()->threads(1);
        Driver d(name=="bus_timing" || name=="status_vblank" || name=="io_alias_reset" || is_phase3(name) || is_phase4(name) || is_phase5(name) || is_phase6b(name),is_phase2(name) || is_phase6b(name));
        if(name.size()==5 && name.substr(0,4)=="ram_" && name[4]>='0' && name[4]<='7')
            ram_matrix(d,unsigned(name[4]-'0'));
        else if(name=="address_space") address_space(d);
        else if(name=="aux_banks") aux_banks(d);
        else if(name=="language_card") language_card(d);
        else if(name=="slot_rom") slot_rom(d);
        else if(name=="boot_protection") boot_protection(d);
        else if(name=="bus_timing") bus_timing(d);
        else if(is_phase2(name)) run_phase2(d,name);
        else if(is_phase3(name)) run_phase3(d,name);
        else if(is_phase4(name)) run_phase4(d,name);
        else if(is_phase5(name)) run_phase5(d,name);
        else if(is_phase6b(name)) run_phase6b(d,name);
        else throw std::runtime_error("unknown scenario");
        d.verify_memory(); d.report(name);
    } catch(const std::exception& e) {
        std::cerr<<"FAIL "<<name<<": "<<e.what()<<"\n"; return 1;
    }
    return 0;
}
