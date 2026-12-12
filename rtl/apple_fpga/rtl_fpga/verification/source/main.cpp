#include "video_reference.h"
#include "rtl_model_cpu.h"
#include "rtl_model_vga.h"
#include "pipe.h"
#include "system_timer.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

using namespace video;
static constexpr unsigned frame_clocks = 800*525*4; // default 100.7 MHz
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

struct Driver {
    rtl_data_t* rtl;
    Raster raster;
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
    }
    void transfer(uint32_t addr, uint8_t data, bool read=false) {
        cpu_bus_t request{addr,data,bool_t(read),FALSE};
        cpu_bus_request(rtl,&request);
        unsigned ticks=0;
        while (!cpu_bus_request_done(rtl) && ticks<200000) { tick(); ++ticks; }
        require(cpu_bus_request_done(rtl),"CPU bus timeout");
        auto* result=cpu_bus_response(rtl);
        require(result!=nullptr,"missing CPU response");
        const auto response=*result;
        pipe_release_buffer(reinterpret_cast<uint8_t*>(result));
        if (response.addr!=addr || bool(response.rw)!=read || response.m1 || response.data!=data) {
            std::fprintf(stderr,"CPU %s address=%06x expected=%02x got=%02x\n",
                         read?"read":"write",unsigned(addr),unsigned(data),unsigned(response.data));
            throw std::runtime_error("incorrect CPU bus response");
        }
        if (!read) ++writes;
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
                              bool flash=false, const std::string& suffix="")
{
    std::vector<uint16_t> expected(captured_pixels);
    unsigned errors=0, lit=0;
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        const auto want=pixel(s,font,x,y,flash);
        lit += want!=0;
        for (unsigned dy=0;dy<2;++dy) for (unsigned dx=0;dx<2;++dx) {
            const unsigned i=(y*2+dy)*SDL_SCREEN_WIDTH+x*2+dx;
            expected[i]=want;
            if (captured[i]!=want) {
                if (errors<8)
                    std::fprintf(stderr,"%s pixel VGA(%u,%u) SDL(%u,%u): expected=%04x actual=%04x\n",
                                 s.name,x,y,x*2+dx,y*2+dy,unsigned(want),unsigned(captured[i]));
                ++errors;
            }
        }
    }
    require(lit!=0,"invalid all-black reference pattern");
    if (dump || errors) {
        write_ppm(std::string(s.name)+suffix+"-actual.ppm",captured);
        write_ppm(std::string(s.name)+suffix+"-expected.ppm",expected);
    }
    return errors;
}

int main(int argc,char** argv)
{
    if (argc<2 || argc>3 || (argc==3 && std::strcmp(argv[2],"--dump"))) {
        std::fprintf(stderr,"Usage: video_tests <scenario> [--dump]\n");
        for (unsigned i=0;i<scenario_count;++i) std::fprintf(stderr,"  %s\n",scenarios[i].name);
        return 2;
    }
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
        p.mem_instance=s.region;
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
