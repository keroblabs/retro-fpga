#include "phase2.h"
#include "cpu_bus.h"
#include <array>
#include <stdexcept>
#include <string>

namespace {
void require(bool ok,const char* message) {if(!ok) throw std::runtime_error(message);}
void c00_state(Driver& d,unsigned state) {
    for(unsigned bit=0;bit<8;++bit)
        d.write(uint16_t(0xc000 + 2*bit+((state>>bit)&1)),uint8_t(~state));
}
void c05_state(Driver& d,unsigned state,bool writes=false) {
    for(unsigned bit=0;bit<8;++bit)
        d.access({uint16_t(0xc050 + 2*bit+((state>>bit)&1)),!writes,uint8_t(state),false});
}
void all_status(Driver& d) {
    for(unsigned a=0xc010;a<=0xc01f;++a) d.read(uint16_t(a));
    d.read(0xc07f);
}
void mmu_probes(Driver& d) {
    // RAMRD/RAMWR, ALTZP, 80STORE, HIRES and PAGE2 are observable
    // through translated pins as well as status. Probe LC and slot state.
    for(auto a:{0x0000,0x01ff,0x0200,0x0400,0x0800,0x2000,0x4000,0xbfff,
                0xd000,0xe000,0xffff}) {
        d.read(uint16_t(a),true); d.write(uint16_t(a),uint8_t(a^0x57));
    }
    d.read(0xc800);
}
void decode(Driver& d) {
    // Every C0xx address, each direction, with contrasting switch/bank/LC
    // starting states. Restore the complete state before each candidate
    // so unintended side effects cannot be hidden by the next access.
    for(unsigned pattern:{0u,255u,0x55u,0xaau}) {
        for(unsigned dir=0;dir<2;++dir) for(unsigned offset=0;offset<256;++offset) {
            d.reset();
            if(pattern&1) d.write(0xc046);
            c00_state(d,pattern);
            c05_state(d,pattern);
            d.write(0xc073,uint8_t(pattern&15));
            d.read(0xc082);
            if(pattern&0x80) {d.read(0xc08b);d.read(0xc08b);}
            d.read(0xc600);
            d.rtl.v_blanking=bool(pattern&2);
            d.rtl.CAS_IN=bool(pattern&1);
            d.access({uint16_t(0xc000 + offset),dir==0,uint8_t(offset^0xa5),bool(offset&1)});
            all_status(d);
            mmu_probes(d);
        }
    }
}
void c00_matrix(Driver& d) {
    d.write(0xc046); d.write(0xc073,7);
    for(unsigned state=0;state<256;++state) {
        c00_state(d,state);
        all_status(d);
        // All 16 C00x reads are non-mutating keyboard mirrors.
        for(unsigned off=0;off<16;++off) {d.read(uint16_t(0xc000 + off));all_status(d);}
        // Every set/clear command from every one of the 256 latch states.
        // Restore the addressed bit only, then verify all eight readbacks.
        for(unsigned off=0;off<16;++off) {
            d.write(uint16_t(0xc000 + off),uint8_t(off^state));
            all_status(d);
            const unsigned bit=off/2;
            d.write(uint16_t(0xc000 + 2*bit+((state>>bit)&1)),0xff);
            all_status(d);
        }
        mmu_probes(d);
    }
}
void c05_matrix(Driver& d) {
    d.write(0xc046);
    for(unsigned state=0;state<256;++state) {
        c05_state(d,state,bool(state&1));
        all_status(d);
        for(unsigned dir=0;dir<2;++dir) for(unsigned off=0;off<16;++off) {
            d.access({uint16_t(0xc050 + off),dir==0,uint8_t(off^state),false});
            all_status(d);
            const unsigned bit=off/2;
            d.read(uint16_t(0xc050 + 2*bit+((state>>bit)&1)));
            all_status(d);
        }
    }
}
void video_controls(Driver& d) {
    d.write(0xc046); d.write(0xc073,0);
    // Cross product: 80STORE, TEXT, MIXED, PAGE2, HIRES, ALTCHAR,
    // 80COL, AN3. Gray order changes one of eight inputs per state.
    for(unsigned i=0;i<256;++i) {
        const unsigned s=i^(i>>1);
        d.write(uint16_t(0xc000 + ((s>>0)&1)));
        d.read(uint16_t(0xc050 + ((s>>1)&1)));
        d.read(uint16_t(0xc052 + ((s>>2)&1)));
        d.read(uint16_t(0xc054 + ((s>>3)&1)));
        d.read(uint16_t(0xc056 + ((s>>4)&1)));
        d.write(uint16_t(0xc00e + ((s>>5)&1)));
        d.write(uint16_t(0xc00c + ((s>>6)&1)));
        d.read(uint16_t(0xc05e + ((s>>7)&1)));
        all_status(d);
        // Raw PAGE2 and the selected CPU bank are independent of the
        // effective video page, including 80STORE forcing video page 1.
        for(unsigned bankmode=0;bankmode<4;++bankmode) {
            d.write(uint16_t(0xc002 + (bankmode&1)));
            d.write(uint16_t(0xc004 + (bankmode>>1)));
            for(auto a:{0x0400,0x07ff,0x0800,0x2000,0x3fff,0x4000}) {
                d.write(uint16_t(a),uint8_t(s)); d.read(uint16_t(a));
            }
        }
    }
}
void status_vblank(Driver& d) {
    // Both VBL states and cassette levels; all status values are checked
    // at each CPU read capture. Full timing for this scenario.
    for(unsigned s=0;s<16;++s) {
        c00_state(d,s*17);
        c05_state(d,255-s*17);
        for(unsigned v=0;v<4;++v) {
            d.rtl.v_blanking=v&1; d.rtl.CAS_IN=(v>>1)&1;
            all_status(d);
            d.read(0xc060); d.read(0xc068);
        }
    }
    // VBL may change mid-read: capture must remain stable until next cycle.
    auto& r=d.rtl;
    for(unsigned blank=0;blank<2;++blank) {
        r.v_blanking=blank; r.core_addr=0xc019;r.core_rw=1;r.core_m1=0;
        r.cpu_done=0;r.cpu_rdata_valid=0;r.cpu_rise_ce=1;d.tick();r.cpu_rise_ce=0;
        const unsigned expected=blank?0:0x80;
        require(r.core_done && r.core_rdata_valid && r.core_rdata==expected,"C019 rise capture");
        r.v_blanking=!blank;
        for(unsigned edge=1;edge<d.half_period();++edge) {
            d.tick(); d.verify_io_outputs();
            require(!r.core_done && r.core_rdata_valid && r.core_rdata==expected,"C019 changed during high");
        }
        r.cpu_fall_ce=1;d.tick();r.cpu_fall_ce=0;
        for(unsigned edge=1;edge<d.half_period();++edge) {
            d.tick();
            require(!r.core_done && r.core_rdata_valid && r.core_rdata==expected,"C019 changed during low");
        }
        require(d.read(0xc019)==(blank?0x80:0),"C019 next read not updated");
    }
}
void alias_reset(Driver& d) {
    d.write(0xc046); c00_state(d,0xff); c05_state(d,0xff);
    d.read(0xc020); d.read(0xc030);
    // Same low-byte addresses outside C0xx must not mutate IOU state.
    // Use all 255 other pages in the CPU address space, both directions.
    for(unsigned page=0;page<256;++page) {
        if(page==0xc0) continue;
        for(unsigned off:{0x00u,0x0du,0x0fu,0x20u,0x30u,0x46u,0x51u,0x55u,0x5fu,0x73u,0x83u}) {
            const auto a=uint16_t(page*256+off);
            d.write(a,0x0f); d.read(a);
        }
        all_status(d);
    }
    // Held address without valid cycle enables may not trigger side effects.
    auto& r=d.rtl;
    for(auto a:{0xc000,0xc00c,0xc050,0xc054,0xc05e,0xc020,0xc030}) {
        r.core_addr=uint16_t(a);r.core_rw=0;r.core_wdata=0;
        r.cpu_rise_ce=0;r.cpu_fall_ce=0;
        for(unsigned i=0;i<2*d.half_period();++i) {d.tick();d.verify_io_outputs();}
        // An orphan fall, without a rise, must be ignored.
        r.cpu_fall_ce=1;d.tick();r.cpu_fall_ce=0;d.verify_io_outputs();
        all_status(d);
    }
    // Reset with active switch access before falling edge.
    r.core_addr=0xc050;r.core_rw=1;r.cpu_rise_ce=1;d.tick();r.cpu_rise_ce=0;
    d.verify_io_outputs();
    d.reset(false);
    r.core_addr=0xc051;r.core_rw=0;r.cpu_rise_ce=1;d.tick();r.cpu_rise_ce=0;
    require(!r.core_done && !r.core_rdata_valid,"IOU cycle while not ready");
    r.cpu_ready=1;r.cpu_fall_ce=1;d.tick();r.cpu_fall_ce=0;
    d.verify_io_outputs();all_status(d);mmu_probes(d);
    c00_state(d,0xff);c05_state(d,0xff);
    d.read(0xc020);d.read(0xc030);
    d.reset();all_status(d);mmu_probes(d);
}
void random_io(Driver& d) {
    uint32_t seed=0x65c02a22u;
    auto next=[&](){seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;};
    for(unsigned i=0;i<32768;++i) {
        const auto v=next();
        const auto a=uint16_t((i%5)?0xc000 + (v&255):(v>>8));
        d.rtl.v_blanking=(v>>24)&1;d.rtl.CAS_IN=(v>>25)&1;
        d.access({a,bool(v&0x100),uint8_t(v>>16),bool(v&0x200)});
        if(i%32==0) {all_status(d);mmu_probes(d);}
        if(i%2048==2047) {d.verify_memory();d.reset();}
    }
}
}
bool is_phase2(const std::string& name) {
    return name=="iou_decode" || name=="c00_matrix" || name=="c05_matrix" ||
           name=="video_controls" || name=="status_vblank" ||
           name=="io_alias_reset" || name=="io_random";
}
void run_phase2(Driver& d,const std::string& name) {
    if(name=="iou_decode") decode(d);
    else if(name=="c00_matrix") c00_matrix(d);
    else if(name=="c05_matrix") c05_matrix(d);
    else if(name=="video_controls") video_controls(d);
    else if(name=="status_vblank") status_vblank(d);
    else if(name=="io_alias_reset") alias_reset(d);
    else if(name=="io_random") random_io(d);
    else throw std::runtime_error("unknown Phase 2 scenario");
}
