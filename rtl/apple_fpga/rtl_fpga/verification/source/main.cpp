#include "video_reference.h"
#include "rtl_model_cpu.h"
#include "rtl_model_vga.h"
#include "pipe.h"
#include "system_timer.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

using namespace video;
static constexpr unsigned clocks_per_pixel = VIDEO_CLOCK_HZ/25175000;
static constexpr unsigned frame_clocks = 800*525*clocks_per_pixel;
static constexpr unsigned refresh_limit = uint64_t(VIDEO_CLOCK_HZ)*VIDEO_REFI_NS/1000000000;
static_assert(clocks_per_pixel==2 || clocks_per_pixel==4);
static constexpr unsigned captured_pixels = SDL_SCREEN_WIDTH*SDL_SCREEN_HEIGHT;
static_assert(SDL_SCREEN_WIDTH == width*2 && SDL_SCREEN_HEIGHT == height*2);
static std::vector<uint16_t> captured(captured_pixels);
static unsigned frames = 0;

static void retrace(void*, uint16_t* pixels)
{
    std::copy_n(pixels,captured.size(),captured.begin());
    ++frames;
}

static void require(bool good, const char* message)
{
    if (!good) throw std::runtime_error(message);
}

// Independent observer of the public VGA pins, separate from the reused
// SDL pixel-capture state machine. Count a complete raster between VSYNC
// rising edges so a partial startup frame cannot satisfy the checks.
struct Raster {
    bool previous_vsync = true, synced = false;
    unsigned total=0, active=0, hlow=0, vlow=0, checked=0;
    void sample(const model_test_t& p) {
        if (!p.vga_pixel_ce) return;
        if (p.vga_vsync_n && !previous_vsync) {
            if (synced) {
                if (total!=800*525 || active!=640*480 || hlow!=96*525 || vlow!=2*800) {
                    std::fprintf(stderr,"Raster counts: total=%u active=%u HSYNC-low=%u VSYNC-low=%u\n",
                                 total,active,hlow,vlow);
                    throw std::runtime_error("incorrect VGA frame timing");
                }
                ++checked;
            }
            synced = true;
            total=active=hlow=vlow=0;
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

// Observe commands on the external SDRAM pins (not internal cache state).
struct MemoryMonitor {
    bool enabled=false, tracking=false;
    unsigned refreshes=0, reads=0, writes=0, max_gap=0, last=0;
    unsigned bank_mask=0, lane_mask=0, observed_cas=0;
    void sample(const model_test_t& p,unsigned cycle) {
        if (!enabled) return;
        const unsigned cmd=(p.SD_ras<<2)|(p.SD_cas<<1)|p.SD_we;
        if (p.SD_cke && !p.SD_cs && cmd==0)
            observed_cas=(p.SD_addr>>4)&7;
        if (!p.SD_ready) { tracking=false; return; }
        if (!tracking) { tracking=true; last=cycle; }
        if (p.SD_cke && !p.SD_cs) {
            if (cmd==1) {
                ++refreshes;
                max_gap=std::max(max_gap,cycle-last);
                last=cycle;
            } else if (cmd==4 || cmd==5) {
                bank_mask |= 1u<<p.SD_ba;
                if (cmd==4) { ++writes; lane_mask |= (~unsigned(p.SD_dqm))&15; }
                else ++reads;
            }
        }
        if (cycle-last>refresh_limit) {
            std::fprintf(stderr,"Refresh overdue: %u clocks, limit %u, cycle %u\n",
                         cycle-last,refresh_limit,cycle);
            throw std::runtime_error("SDRAM refresh deadline missed");
        }
    }
    void report() const {
        std::printf("SDRAM: %u reads, %u writes, %u refreshes, max observed gap %u/%u clocks, banks=%x lanes=%x CAS=%u\n",
                    reads,writes,refreshes,max_gap,refresh_limit,bank_mask,lane_mask,observed_cas);
    }
};

struct Driver {
    rtl_data_t* rtl;
    Raster raster;
    MemoryMonitor memory;
    unsigned writes=0;
    explicit Driver(rtl_data_t* model): rtl(model) {}
    void tick() {
        rtl_iterate(rtl);
        const auto& p = *rtl->p_model;
        if (p.phase_overrun || p.fetch_error || p.video_underrun) {
            std::fprintf(stderr,"cycle=%u phase_overrun=%u fetch_error=%u video_underrun=%u cpu_ready=%u\n",
                         rtl->clock_counter,unsigned(p.phase_overrun),unsigned(p.fetch_error),
                         unsigned(p.video_underrun),unsigned(p.cpu_ready));
            throw std::runtime_error("sticky RTL error");
        }
        raster.sample(p);
        memory.sample(p,rtl->clock_counter);
    }
    uint8_t response(const cpu_bus_t& request) {
        const auto addr=request.addr;
        const auto data=request.data;
        const bool read=request.rw;
        unsigned ticks=0;
        while (!cpu_bus_request_done(rtl) && ticks<200000) { tick(); ++ticks; }
        require(cpu_bus_request_done(rtl),"CPU bus timeout");
        auto* result=cpu_bus_response(rtl);
        require(result!=nullptr,"missing CPU response");
        const auto response=*result;
        pipe_release_buffer(reinterpret_cast<uint8_t*>(result));
        if (response.addr!=addr || bool(response.rw)!=read || response.m1!=request.m1 || response.data!=data) {
            std::fprintf(stderr,"CPU %s address=%06x expected=%02x got=%02x\n",
                         read?"read":"write",unsigned(addr),unsigned(data),unsigned(response.data));
            throw std::runtime_error("incorrect CPU bus response");
        }
        if (!read) ++writes;
        return response.data;
    }
    uint8_t transfer(uint32_t addr,uint8_t data,bool read=false,bool instruction=false) {
        cpu_bus_t request{addr,data,bool_t(read),bool_t(instruction)};
        cpu_bus_request(rtl,&request);
        return response(request);
    }
};

static Font load_font()
{
    Font font{};
    auto* f=std::fopen(VIDEO_CHAR_ROM,"r");
    require(f!=nullptr,"cannot open production character ROM");
    for (auto& byte:font) {
        unsigned v=0;
        if (std::fscanf(f,"%x",&v)!=1 || v>255) {
            std::fclose(f);
            throw std::runtime_error("invalid character ROM");
        }
        byte=uint8_t(v);
    }
    std::fclose(f);
    return font;
}

static void load_display(Driver& d,const Scenario& s)
{
    // Use real CPU transactions for every visible memory byte. Both banks
    // get different data, even in narrow modes, to expose incorrect selection.
    const bool hires=s.mode==Mode::Hires;
    if (hires) {
        const unsigned lines=s.mixed?160:192;
        for (unsigned line=0;line<lines;++line)
            for (unsigned col=0;col<40;++col)
                for (bool aux:{false,true})
                    d.transfer(address(s,true,line,col,aux),hires_byte(s,line,col,aux));
        for (bool aux:{false,true}) {
            d.transfer(address(s,true,0,0,aux),hires_byte(s,0,0,aux),true);
            d.transfer(address(s,true,lines-1,39,aux),hires_byte(s,lines-1,39,aux),true);
        }
    }
    if (!hires || s.mixed) {
        const unsigned first=s.mixed?20:0;
        const bool text=s.mode==Mode::Text || s.mixed;
        for (unsigned row=first;row<24;++row)
            for (unsigned col=0;col<40;++col)
                for (bool aux:{false,true})
                    d.transfer(address(s,false,row*8,col,aux),
                               text?text_byte(s,row,col,aux):lores_byte(s,row,col,aux));
        for (bool aux:{false,true})
            d.transfer(address(s,false,23*8,39,aux),
                       text?text_byte(s,23,39,aux):lores_byte(s,23,39,aux),true);
    }
}

static void write_ppm(const std::string& path,const std::vector<uint16_t>& data)
{
    auto* f=std::fopen(path.c_str(),"wb");
    if (!f) { std::fprintf(stderr,"cannot write %s\n",path.c_str()); return; }
    std::fprintf(f,"P6\n%u %u\n255\n",width,height);
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        const unsigned p=data[(y*2)*SDL_SCREEN_WIDTH+x*2];
        const unsigned char rgb[3]={static_cast<unsigned char>(((p>>11)&31)*255/31),
                                    static_cast<unsigned char>(((p>>5)&63)*255/63),
                                    static_cast<unsigned char>((p&31)*255/31)};
        std::fwrite(rgb,1,3,f);
    }
    std::fclose(f);
}

static unsigned compare_frame(const Scenario& s,const Font& font,bool dump,
                              bool flash=false, const std::string& suffix="",
                              const Scenario* upper=nullptr, unsigned split=0,
                              unsigned guard=0)
{
    std::vector<uint16_t> expected(captured_pixels);
    unsigned errors=0, lit=0, samples=0;
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        const auto want=pixel(upper && y<split ? *upper : s,font,x,y,flash);
        const bool check=!(upper && guard && y>=split-guard && y<split+guard);
        lit += want!=0;
        for (unsigned dy=0;dy<2;++dy) for (unsigned dx=0;dx<2;++dx) {
            const unsigned i=(y*2+dy)*SDL_SCREEN_WIDTH+x*2+dx;
            expected[i]=want;
            if (check) ++samples;
            if (check && captured[i]!=want) {
                if (errors<8)
                    std::fprintf(stderr,"%s pixel VGA(%u,%u) SDL(%u,%u): expected=%04x actual=%04x\n",
                                 s.name,x,y,x*2+dx,y*2+dy,unsigned(want),unsigned(captured[i]));
                ++errors;
            }
        }
    }
    require(lit!=0,"invalid all-black reference pattern");
    if (guard) std::printf("Compared %u samples; %u excluded near live switch\n",samples,captured_pixels-samples);
    if (dump || errors) {
        write_ppm(std::string(s.name)+suffix+"-actual.ppm",captured);
        write_ppm(std::string(s.name)+suffix+"-expected.ppm",expected);
    }
    return errors;
}

// Phase 3: transitions are executed on one continuously running RTL instance.
// The only control inputs are public soft switches and CPU transactions.
static Scenario named(const char* name)
{
    for (unsigned i=0;i<scenario_count;++i)
        if (std::strcmp(name,scenarios[i].name)==0) return scenarios[i];
    throw std::runtime_error("unknown reference scenario");
}

static void apply_mode(Driver& d,const Scenario& s)
{
    auto& p=*d.rtl->p_model;
    p.SW_TEXT=s.mode==Mode::Text;
    p.SW_HIRES=s.mode==Mode::Hires;
    p.SW_MIXED=s.mixed;
    p.SW_PAGE2=s.page2;
    p.SW_ALTCHAR=s.alternate;
    p.SW_80COL=s.text80;
    p.dhires_enable=s.wide;
    p.color_enable=s.color;
    p.cpu_sdram_n=FALSE;
}

static void advance_frames(Driver& d,unsigned count)
{
    const unsigned target=frames+count;
    for (unsigned clocks=0;frames<target && clocks<(count+1)*frame_clocks;++clocks)
        d.tick();
    require(frames==target,"dynamic retrace timeout");
    require(d.rtl->p_model->v_blanking,"retrace callback outside vertical blanking");
}

static void wait_active(Driver& d,unsigned y,unsigned x=0)
{
    // The independent public-pin observer counts DE samples since VSYNC.
    // No internal raster counters or fetch pointers are read.
    const unsigned start=frames, target=y*width+x+1;
    require(d.raster.synced && d.raster.active<target,"active scan target already passed");
    for (unsigned clocks=0;d.raster.active<target && clocks<frame_clocks;++clocks) {
        d.tick();
        require(frames==start,"missed active scan target");
    }
    require(d.raster.active==target && d.rtl->p_model->vga_de &&
            !d.rtl->p_model->v_blanking,"not at requested active scan position");
}

static void checkpoint(Driver& d,const Scenario& s,const Font& font,bool dump,
                       const std::string& label,const Scenario* upper=nullptr,
                       unsigned split=0,unsigned guard=0)
{
    require(d.raster.checked>0,"no complete dynamic raster checked");
    // Only the ALTCHAR test uses low character codes; it checks
    // that all checkpoints precede the first flash transition.
    if (s.pattern==Pattern::AllGlyphs)
        require(frames<15,"dynamic glyph case reached flash transition");
    const unsigned errors=compare_frame(s,font,dump,false,"-"+label,upper,split,guard);
    std::printf("%s frame %u (%s): %u mismatches\n",s.name,frames,label.c_str(),errors);
    if (errors) throw std::runtime_error("dynamic frame mismatch: "+label);
}

static void display_next(Driver& d,const Scenario& s,const Font& font,bool dump,
                         const std::string& label)
{
    require(d.rtl->p_model->v_blanking,"mode change outside vertical blanking");
    apply_mode(d,s);
    advance_frames(d,1); // no discarded frames: first new active frame must match
    checkpoint(d,s,font,dump,label);
}

static void write_text_row(Driver& d,const Scenario& s,unsigned row)
{
    for (unsigned col=0;col<40;++col)
        for (bool aux:{false,true})
            d.transfer(address(s,false,row*8,col,aux),text_byte(s,row,col,aux));
}

static void write_hires_line(Driver& d,const Scenario& s,unsigned line)
{
    for (unsigned col=0;col<40;++col)
        for (bool aux:{false,true})
            d.transfer(address(s,true,line,col,aux),hires_byte(s,line,col,aux));
}

static void scroll_once(Driver& d,const Scenario& before,const Scenario& after)
{
    // Copy ascending rows so each source is still intact. Every byte is
    // actually read through the CPU port, then written through the same port.
    // Even in TEXT40 scroll AUX as a distinct guard pattern.
    for (unsigned row=0;row<23;++row)
        for (unsigned col=0;col<40;++col)
            for (bool aux:{false,true}) {
                const auto value=d.transfer(address(before,false,(row+1)*8,col,aux),
                                            text_byte(before,row+1,col,aux),true);
                d.transfer(address(after,false,row*8,col,aux),value);
            }
    write_text_row(d,after,23);
    for (bool aux:{false,true}) {
        d.transfer(address(after,false,0,0,aux),text_byte(after,0,0,aux),true);
        d.transfer(address(after,false,23*8,39,aux),text_byte(after,23,39,aux),true);
    }
}

// Phase 4 patterns avoid displayed MAIN/AUX0 screen addresses. The
// independent expected-byte scoreboard never reads the SDRAM model array.
static uint32_t prng(uint32_t& state)
{
    state ^= state<<13;
    state ^= state>>17;
    state ^= state<<5;
    return state;
}

static void stress_test(const std::string& name,Driver& d,const Font& font,bool dump)
{
    Scenario s=named("dhires_color");
    s.name=name.c_str();
    d.memory.enabled=true;
    load_display(d,s);
    advance_frames(d,1);
    apply_mode(d,s);
    advance_frames(d,1);
    checkpoint(d,s,font,dump,"initial");
    require(d.memory.observed_cas==VIDEO_CAS_LATENCY,"SDRAM programmed wrong CAS");
    const unsigned baseline_refreshes=d.memory.refreshes;
    const unsigned baseline_writes=d.memory.writes;
    const unsigned baseline_frames=frames;
    if (name=="cache_coherence") {
        // Linear backing memory beyond the first 128 KiB. 1024-byte
        // strides collide in a 256-line, four-byte direct-mapped cache.
        // Also exercise every physical SDRAM bank, independent of Apple RAM size.
        for (unsigned bank=0;bank<4;++bank) {
            const uint32_t a=(bank<<22)|0x22000, b=a+0x400;
            for (unsigned lane=0;lane<4;++lane) {
                d.transfer(a+lane,uint8_t(0x30+lane+bank*4));
                d.transfer(b+lane,uint8_t(0x70+lane+bank*4));
            }
            for (unsigned repeat=0;repeat<64;++repeat) {
                const unsigned lane=repeat%4;
                uint8_t old=uint8_t(0x30+lane+bank*4);
                if (repeat>=4) old=uint8_t(0xc0+((repeat-4+bank*17)%64));
                const uint8_t value=uint8_t(0xc0+((repeat+bank*17)%64));
                d.transfer(a+lane,old,true,false);
                d.transfer(a+lane,old,true,true);
                d.transfer(a+lane,value);
                d.transfer(a+lane,value,true,true);
                d.transfer(a+lane,value,true,false);
                for (unsigned neighbour=0;neighbour<4;++neighbour) {
                    unsigned last=repeat-(repeat%4)+neighbour;
                    if (last>repeat && last>=4) last-=4;
                    const uint8_t expect=(last>repeat)
                        ? uint8_t(0x30+neighbour+bank*4)
                        : uint8_t(0xc0+((last+bank*17)%64));
                    d.transfer(a+neighbour,expect,true,neighbour%2);
                }
                d.transfer(b+lane,uint8_t(0x70+lane+bank*4),true,false);
                d.transfer(b+lane,uint8_t(0x70+lane+bank*4),true,true);
                d.transfer(a+lane,value,true,false);
                d.transfer(a+lane,value,true,true);
            }
        }
    } else if (name=="memory_random" || name=="refresh_traffic") {
        // First 136 probes: eight bytes in each of the 17 Apple RAM
        // banks. Remaining probes retain coverage of all physical SDRAM
        // banks, including backing storage outside the Apple RAM range.
        std::array<uint32_t,256> addr{};
        std::array<uint8_t,256> expected{};
        for (unsigned i=0;i<256;++i) {
            if (i<17*8)
                addr[i]=((i/8)<<16)|0x9000|(i%8);
            else {
                const unsigned j=i-17*8;
                addr[i]=((j%4)<<22)|0x180000|((j/4)*0x400)|(j%4);
            }
            expected[i]=uint8_t(0x31+i*13);
            d.transfer(addr[i],expected[i]);
        }
        uint32_t seed=0x65c02a11u;
        unsigned operations=0, checked_frames=0, hot_reads=0;
        unsigned last_frame=frames;
        // Each iteration has real bus traffic, even when the cache hits.
        // Run for at least eight complete raster intervals and 50k requests.
        // Check each newly captured frame before it can be overwritten.
        while (operations<50000 || frames<baseline_frames+8) {
            const uint32_t r=prng(seed);
            unsigned i=(r>>8)&255;
            if (name=="refresh_traffic") {
                // Long bursts of repeated I/D cache hits, alternating with
                // conflicting addresses and write-heavy traffic.
                const unsigned epoch=(operations/2048)%3;
                if (epoch==0) i=0;
                if (epoch==0) {
                    d.transfer(addr[i],expected[i],true,operations%2);
                    ++hot_reads;
                } else if (epoch==1 || (r&3)==0) {
                    expected[i]=uint8_t(r>>24);
                    d.transfer(addr[i],expected[i]);
                } else d.transfer(addr[i],expected[i],true,r&1);
            } else if ((r&3)==0) {
                expected[i]=uint8_t(r>>24);
                d.transfer(addr[i],expected[i]);
            } else d.transfer(addr[i],expected[i],true,r&1);
            ++operations;
            if (frames!=last_frame) {
                require(frames==last_frame+1,"stress skipped a captured frame");
                checkpoint(d,s,font,dump,"traffic-"+std::to_string(frames));
                ++checked_frames;
                last_frame=frames;
            }
            require(operations<500000,"stress failed to advance raster");
        }
        for (unsigned i=0;i<256;++i) {
            d.transfer(addr[i],expected[i],true,false);
            d.transfer(addr[i],expected[i],true,true);
        }
        require(checked_frames>=7,"insufficient frames under CPU traffic");
        if (name=="refresh_traffic") require(hot_reads>=2048,"no sustained cache-hit burst");
        std::printf("Traffic: %u requests, %u checked live frames, %u repeated hot reads, seed 65c02a11\n",
                    operations,checked_frames,hot_reads);
    } else if (name=="reset_recovery") {
        const uint32_t address=0x22000;
        d.transfer(address,0x69);
        d.transfer(address+1,0x5a);
        d.transfer(address,0x69,true,true);
        // One unread completion, one armed write (presented in low CPU
        // phase, not yet captured), and one queued write. Reset must cancel
        // all three host requests, without committing either write.
        cpu_bus_t req{address,0,TRUE,FALSE};
        cpu_bus_request(d.rtl,&req);
        for (unsigned n=0;!cpu_bus_request_done(d.rtl)&&n<200000;++n) d.tick();
        require(cpu_bus_request_done(d.rtl),"missing unread response before reset");
        req={address+1,0xe1,FALSE,FALSE};
        cpu_bus_request(d.rtl,&req);
        for (unsigned n=0;d.rtl->p_model->cpu_rw&&n<200000;++n) d.tick();
        require(!d.rtl->p_model->cpu_rw && !d.rtl->p_model->cpu_clk,
                "write not armed before reset");
        req={address+2,0xe2,FALSE,FALSE};
        cpu_bus_request(d.rtl,&req);
        rtl_reset(d.rtl);
        require(!cpu_bus_request_done(d.rtl) && d.rtl->p_model->cpu_rw &&
                !d.rtl->p_model->cpu_ready,"reset did not cancel transactions");
        // Reset only the external video observer's capture bookkeeping,
        // not SDRAM storage. Real RTL reinitializes SDRAM and its caches.
        rtl_vga_bus_init(d.rtl,0);
        frames=0;
        d.raster=Raster{};
        d.memory=MemoryMonitor{};
        d.memory.enabled=true;
        d.transfer(address,0x69,true,true); // queued before SDRAM ready
        d.transfer(address+1,0x5a,true,false);
        d.transfer(address+2,0xa0,true,false);
        d.transfer(address+1,0xb7);
        d.transfer(address+1,0xb7,true,true);
        advance_frames(d,1);
        apply_mode(d,s);
        advance_frames(d,1);
        checkpoint(d,s,font,dump,"after-reset");
        require(d.memory.observed_cas==VIDEO_CAS_LATENCY,"reset programmed wrong CAS");
        require(d.memory.refreshes>0,"no refresh after reset");
        d.memory.report();
        return;
    }
    advance_frames(d,2);
    checkpoint(d,s,font,dump,"final");
    require(d.memory.refreshes>baseline_refreshes,"no refresh during stress");
    require(d.memory.writes>baseline_writes,"no physical writes during stress");
    require(d.memory.bank_mask==15 && d.memory.lane_mask==15,
            "missing physical bank or write byte lane coverage");
    d.memory.report();
}

static const char* dynamic_names[] = {
    "live_pages", "live_hires_pages", "live_modes", "live_altchar", "scroll40", "scroll80",
    "aux_bank_isolation",
    "active_text_writes", "active_hires_writes", "midframe_page", "midline_modes",
    "cache_coherence", "memory_random", "refresh_traffic", "reset_recovery"
};

static bool is_dynamic(const char* name)
{
    for (const char* n:dynamic_names) if (std::strcmp(name,n)==0) return true;
    return false;
}

static void dynamic_test(const char* test,Driver& d,const Font& font,bool dump)
{
    const std::string name=test;
    if (name=="cache_coherence" || name=="memory_random" ||
        name=="refresh_traffic" || name=="reset_recovery") {
        stress_test(name,d,font,dump);
        std::printf("PASS %s: %u CPU writes, %u Hz CAS %u, no RTL errors\n",
                    test,d.writes,VIDEO_CLOCK_HZ,VIDEO_CAS_LATENCY);
        return;
    }
    Scenario a=named("text40"), b=named("text40_page2");
    auto tag=[&](Scenario& s){s.name=test;};
    auto start=[&](const Scenario& s) {
        // Establish a fully new baseline after preload, independent of
        // any source lines already buffered during that preload.
        advance_frames(d,1);
        apply_mode(d,s);
        advance_frames(d,1);
        checkpoint(d,s,font,dump,"initial");
    };

    // With both banks in steady state, at even VGA row y (source line
    // (y-48)/2) the next source line is filling in the freed bank.
    // x=100 is safely after its first request and before its twentieth
    // response (one word per CPU period, 24 pixels). The next snapshot
    // occurs after this doubled row, so the first new VGA row is y+4.
    // Check every pixel including both rows of the in-flight source line.
    auto switch_midline=[&](const Scenario& old_mode,const Scenario& new_mode,
                            unsigned y,const std::string& label) {
        require(y>=48 && y<=424 && !(y&1),"invalid doubled-row transition");
        wait_active(d,y,100);
        const unsigned frame=frames, writes=d.writes;
        apply_mode(d,new_mode);
        advance_frames(d,1);
        require(frames==frame+1 && d.writes==writes,"unexpected frame/write during switch");
        checkpoint(d,new_mode,font,dump,label+"-split",&old_mode,y+4);
        advance_frames(d,1);
        checkpoint(d,new_mode,font,dump,label+"-settled");
    };

    if (name=="live_pages" || name=="midframe_page") {
        // Both text pages are populated once. Flip only the external page
        // selector; an accidental write or reset cannot hide stale video.
        tag(a); tag(b);
        load_display(d,a); load_display(d,b);
        start(a);
        if (name=="midframe_page") {
            switch_midline(a,b,200,"page2");
        } else {
            display_next(d,b,font,dump,"page2-40");
            display_next(d,a,font,dump,"page1-40");
            a.text80=a.wide=true; b.text80=b.wide=true;
            display_next(d,a,font,dump,"page1-80");
            display_next(d,b,font,dump,"page2-80");
            display_next(d,a,font,dump,"return-page1-80");
        }
    } else if (name=="live_hires_pages") {
        a=named("hires_mono"); b=named("hires_color");
        tag(a); tag(b); a.color=true;
        load_display(d,a); load_display(d,b); start(a);
        display_next(d,b,font,dump,"hgr-page2");
        display_next(d,a,font,dump,"hgr-page1");
        a.wide=a.text80=true; b.wide=b.text80=true;
        display_next(d,a,font,dump,"dhgr-page1");
        display_next(d,b,font,dump,"dhgr-page2");
        display_next(d,a,font,dump,"dhgr-return-page1");
    } else if (name=="live_modes") {
        // Text page 1 and LORES page 2 occupy distinct storage. HGR uses
        // page 1 at $2000. Mixed text reuses the existing text page.
        Scenario lo=named("double_lores"), hi=named("hires_mono");
        tag(a); tag(lo); tag(hi);
        load_display(d,a); load_display(d,lo); load_display(d,hi);
        start(a);
        Scenario next=a;
        next.text80=next.wide=true;
        display_next(d,next,font,dump,"text80");
        next=lo; next.wide=next.text80=false; next.color=false;
        display_next(d,next,font,dump,"lores40");
        display_next(d,lo,font,dump,"double-lores");
        display_next(d,hi,font,dump,"hires-mono");
        next=hi; next.color=true;
        display_next(d,next,font,dump,"hires-color");
        next.wide=next.text80=true;
        display_next(d,next,font,dump,"dhires-color");
        next.color=false;
        display_next(d,next,font,dump,"dhires-mono");
        next.color=true; next.mixed=true;
        display_next(d,next,font,dump,"mixed80");
        next.wide=next.text80=false;
        display_next(d,next,font,dump,"mixed40");
        display_next(d,a,font,dump,"return-text40");
    } else if (name=="midline_modes") {
        // Disjoint text/LORES pages plus HGR storage. Mode changes must
        // affect address, glyph and pixel interpretation together.
        Scenario lo=named("double_lores"), hi=named("hires_mono");
        tag(a); tag(lo); tag(hi);
        load_display(d,a); load_display(d,lo); load_display(d,hi);
        start(a);
        Scenario wide=hi; wide.wide=wide.text80=wide.color=true;
        switch_midline(a,wide,200,"text-to-dhgr");
        switch_midline(wide,hi,200,"dhgr-to-hgr");
        switch_midline(hi,lo,200,"hgr-to-dlores");
        switch_midline(lo,a,200,"dlores-to-text");
    } else if (name=="live_altchar") {
        a=named("text80"); tag(a);
        a.pattern=Pattern::AllGlyphs;
        load_display(d,a); start(a);
        b=a; b.alternate=true;
        display_next(d,b,font,dump,"alternate");
        display_next(d,a,font,dump,"normal");
        display_next(d,b,font,dump,"alternate-again");
        display_next(d,a,font,dump,"return-normal");
    } else if (name=="aux_bank_isolation") {
        // Logical MAIN=bank 0, AUX0=bank 1, AUX1..15=banks 2..16.
        // Each extra AUX bank receives different data at screen-like
        // offsets and at both ends of its 64 KiB range. No video switch
        // or RAM preload is used to hide accidental aliasing.
        a=named("text80"); tag(a);
        b=named("dhires_color"); tag(b);
        load_display(d,a); load_display(d,b); start(a);
        constexpr unsigned offsets[]={0,1,0x400,0x401,0x800,0x2000,
                                      0x2001,0x4000,0xfffe,0xffff};
        auto value=[](unsigned bank,unsigned i) {
            return uint8_t(0x31+bank*11+i*19);
        };
        // Test MAIN/AUX0 boundary addresses away from visible screen data.
        for (unsigned bank=0;bank<17;++bank) {
            for (unsigned i=0;i<10;++i) {
                if (bank<2 && i>=2 && i<8) continue;
                d.transfer((bank<<16)|offsets[i],value(bank,i));
            }
        }
        for (unsigned bank=0;bank<17;++bank)
            for (unsigned i=0;i<10;++i) {
                if (bank<2 && i>=2 && i<8) continue;
                d.transfer((bank<<16)|offsets[i],value(bank,i),true,false);
                d.transfer((bank<<16)|offsets[i],value(bank,i),true,true);
            }
        advance_frames(d,2);
        checkpoint(d,a,font,dump,"text-unchanged");
        display_next(d,b,font,dump,"hires-unchanged");
        // Change every visible-address sentinel in extra AUX banks while
        // graphics is running; MAIN/AUX0 must remain exactly unchanged.
        for (unsigned bank=2;bank<17;++bank)
            for (unsigned i=2;i<8;++i)
                d.transfer((bank<<16)|offsets[i],uint8_t(value(bank,i)^0xff));
        for (unsigned bank=2;bank<17;++bank)
            for (unsigned i=0;i<10;++i)
                d.transfer((bank<<16)|offsets[i],
                           uint8_t(value(bank,i)^((i>=2&&i<8)?0xff:0)),true);
        advance_frames(d,2);
        checkpoint(d,b,font,dump,"hires-after-aux-writes");
        display_next(d,a,font,dump,"text-after-aux-writes");
        std::printf("Verified distinct MAIN/AUX0..15 bank boundaries and video isolation\n");
    } else if (name=="scroll40" || name=="scroll80") {
        a=named(name=="scroll80"?"text80":"text40"); tag(a);
        load_display(d,a); start(a);
        for (unsigned n=1;n<=2;++n) {
            wait_active(d,100);
            b=a; b.scroll_rows=n;
            const unsigned before=d.writes;
            scroll_once(d,a,b);
            require(d.writes-before==1920,"scroll did not write both banks/all rows");
            // Scrolling can overlap visible scanning; compare only a
            // complete frame after the final write, not an atomic scroll.
            advance_frames(d,2);
            checkpoint(d,b,font,dump,"scroll-"+std::to_string(n));
            a=b;
        }
    } else if (name=="active_text_writes" || name=="active_hires_writes") {
        const bool hires=name=="active_hires_writes";
        a=named(hires?"dhires_color":"text80"); tag(a);
        load_display(d,a); start(a);
        wait_active(d,200);
        const unsigned frame=frames, before=d.writes;
        b=a; b.edits=3;
        // Early row/line has already scanned; late row/line is far ahead
        // of the line buffers. Write both during this same active frame.
        if (hires) {
            write_hires_line(d,b,24);
            write_hires_line(d,b,160);
        } else {
            write_text_row(d,b,3);
            write_text_row(d,b,20);
        }
        require(frames==frame && d.raster.active<300*width &&
                d.writes-before==160,"writes missed intended active-scan window");
        // Expected current frame: early row still old, late row new.
        Scenario partial=a; partial.edits=2;
        advance_frames(d,1);
        checkpoint(d,partial,font,dump,"same-frame");
        advance_frames(d,1);
        checkpoint(d,b,font,dump,"next-frame");
        // Restore original bytes and prove the updates are reversible.
        if (hires) { write_hires_line(d,a,24); write_hires_line(d,a,160); }
        else { write_text_row(d,a,3); write_text_row(d,a,20); }
        advance_frames(d,2);
        checkpoint(d,a,font,dump,"restored");
    } else {
        throw std::runtime_error("unknown dynamic test");
    }
    std::printf("PASS %s: %u CPU writes, %u complete rasters, no reset or RTL errors\n",
                test,d.writes,d.raster.checked);
}

static int run_dynamic(const char* name,bool dump)
{
    rtl_data_t* rtl=nullptr;
    try {
        const auto font=load_font();
        system_timer_init();
        rtl=static_cast<rtl_data_t*>(rtl_init(FALSE));
        require(rtl!=nullptr,"RTL initialization failed");
        rtl_vga_bus_set_retrace_callback(retrace);
        rtl_reset(rtl);
        Driver d(rtl);
        dynamic_test(name,d,font,dump);
        rtl_destroy(rtl);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr,"FAIL %s: %s\n",name,e.what());
        if (rtl) rtl_destroy(rtl);
        return 1;
    }
}

int main(int argc,char** argv)
{
    if (argc<2 || argc>3 || (argc==3 && std::strcmp(argv[2],"--dump"))) {
        std::fprintf(stderr,"Usage: video_tests <scenario> [--dump]\n");
        for (unsigned i=0;i<scenario_count;++i) std::fprintf(stderr,"  %s\n",scenarios[i].name);
        for (const char* name:dynamic_names) std::fprintf(stderr,"  %s\n",name);
        return 2;
    }
    if (is_dynamic(argv[1])) return run_dynamic(argv[1],argc==3);
    const Scenario* selected=nullptr;
    for (unsigned i=0;i<scenario_count;++i)
        if (std::strcmp(argv[1],scenarios[i].name)==0) selected=&scenarios[i];
    if (!selected) { std::fprintf(stderr,"unknown scenario: %s\n",argv[1]); return 2; }
    const Scenario& s=*selected;
    rtl_data_t* rtl=nullptr;
    try {
        const auto font=load_font();
        verify_vector_coverage(s);
        system_timer_init();
        rtl=static_cast<rtl_data_t*>(rtl_init(FALSE));
        require(rtl!=nullptr,"RTL initialization failed");
        rtl_vga_bus_set_retrace_callback(retrace);
        rtl_reset(rtl);
        auto& p=*rtl->p_model;
        p.SW_TEXT=s.mode==Mode::Text;
        p.SW_HIRES=s.mode==Mode::Hires;
        p.SW_MIXED=s.mixed;
        p.SW_PAGE2=s.page2;
        p.SW_ALTCHAR=s.alternate;
        p.SW_80COL=s.text80;
        p.dhires_enable=s.wide;
        p.color_enable=s.color;
        p.cpu_sdram_n=FALSE;
        Driver driver(rtl);
        load_display(driver,s);
        const unsigned target=frames+2; // discard potentially partial frame after last write
        for (unsigned clocks=0;frames<target && clocks<3*frame_clocks;++clocks) driver.tick();
        require(frames>=target,"no complete post-write VGA frame");
        require(driver.raster.checked>0,"no complete pin-level raster verified");
        require(rtl->clock_counter < 14*frame_clocks,"test reached character flash transition");
        uint64_t errors=compare_frame(s,font,argc==3);
        unsigned comparisons=1;
        if (s.flash_cycle) {
            // A retrace callback follows the frame whose active image
            // has just finished. Falling VSYNC #15 changes the flash
            // state for active image #16; #30 restores the reset phase.
            // Count public frame callbacks, never peek at internal flash_clk.
            for (unsigned wanted : {14u,15u,16u,17u,29u,30u,31u,32u}) {
                for (unsigned ticks=0;frames<wanted && ticks<33*frame_clocks;++ticks)
                    driver.tick();
                require(frames==wanted,"flash frame timeout or skipped retrace");
                const bool flash=wanted>=16 && wanted<=30;
                const unsigned mismatches=compare_frame(s,font,argc==3,flash,
                    "-frame"+std::to_string(wanted));
                ++comparisons;
                errors+=mismatches;
                std::printf("%s frame %u expected flash phase %u: %u mismatches\n",
                            s.name,wanted,unsigned(flash),mismatches);
            }
        }
        if (errors) {
            std::fprintf(stderr,"FAIL %s: %llu of %llu SDL samples differ across %u compared frames (see PPM pairs)\n",
                         s.name,static_cast<unsigned long long>(errors),
                         static_cast<unsigned long long>(captured_pixels)*comparisons,comparisons);
            rtl_destroy(rtl);
            return 1;
        }
        std::printf("PASS %s: %u CPU writes, %u complete rasters, %llu pixel samples across %u compared frames, no RTL errors\n",
                    s.name,driver.writes,driver.raster.checked,
                    static_cast<unsigned long long>(captured_pixels)*comparisons,comparisons);
        rtl_destroy(rtl);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr,"FAIL %s: %s\n",s.name,e.what());
        if (rtl) rtl_destroy(rtl);
        return 1;
    }
}
