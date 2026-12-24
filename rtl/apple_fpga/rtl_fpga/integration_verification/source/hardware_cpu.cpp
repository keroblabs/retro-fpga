// Phase 6D: autonomous P65C816 execution. The host never drives CPU
// address, data, valid, enable, halt acknowledgement or response pins.
#include "rtl_model_sdram.h"
#include "rtl_model_vga.h"
#include "verilated.h"
#include "cpu_bus.h"
#include "spi_controller.h"
#include "mmu_reference.h"
#include "iou_reference.h"
#include "video_reference.h"
#include "rom_download_stream.h"
#include "sd_card_model.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
constexpr unsigned CLOCK_HZ=INTEGRATION_CLOCK_HZ;
constexpr unsigned PERIOD=CLOCK_HZ==100700000 ? 96 : 48;
constexpr unsigned HALF=PERIOD/2;
constexpr unsigned FRAME_CLOCKS=800*525*(CLOCK_HZ/25175000);
constexpr unsigned REFRESH_LIMIT=uint64_t(CLOCK_HZ)*INTEGRATION_REFI_NS/1000000000;
#include "pin_observers.inc"
#include "boot_protocol.inc"

uint32_t physical(uint32_t address) {
    if(address<0x10000) return 2*address+1;
    if(address<0x20000) return 2*(address-0x10000);
    return address;
}

struct Hardware {
    model_test_t p;
    Driver driver{p};
    rtl_data_t pins{&p,0,FALSE};
    Raster raster;
    MemoryMonitor memory;
    MmuReference mmu;
    IouReference iou;
    std::optional<SdCardModel> card;
    boot_prom::Image boot{};
    std::vector<uint8_t> expected=std::vector<uint8_t>(0x110000,0xa0);
    std::vector<bool> written=std::vector<bool>(0x110000,false);
    const std::vector<uint8_t>* stream=nullptr;
    std::array<unsigned,65536> image_counts{};
    std::array<unsigned,6> handoff_counts{};
    unsigned retired=0, bus_cycles=0, internal_cycles=0, latest_response=0;
    unsigned image_writes=0, requests=0, releases=0, received=0;
    unsigned last_rise=0,last_fall=0,rises=0,falls=0;
    unsigned fail_fetches=0, halt_edges=0, resume_edges=0;
    bool reset_lo=false,reset_hi=false,first_fetch=false;
    bool handoff_fetch=false,vector_lo=false,vector_hi=false,entered=false;
    bool slot7_boot=false, sd_sector_fetch=false;
    bool active=false,valid=false,allow_halt=false;
    Request req{};
    Mapping mapping{Owner::Local,0,{}};
    std::optional<uint8_t> wanted;
    unsigned completions=0;
    uint8_t value=0;
    struct RetireTrace {unsigned edge,address,data; bool valid,read,m1;};
    std::array<RetireTrace,48> trace{};
    unsigned trace_next=0,trace_count=0;
    bool irq_probe_armed=false;
    unsigned irq_vectors=0, irq_handler_fetches=0;

    Hardware() {
        std::ifstream file(INTEGRATION_BOOT_ROM);
        unsigned byte=0;
        for(auto& v:boot) {
            require(bool(file>>std::hex>>byte)&&byte<=255,"invalid boot PROM");
            v=uint8_t(byte);
        }
        require(!(file>>byte),"extra PROM bytes");
        driver.advance=[this](uint16_t){period();};
        p.clk=0; p.reset_n=0; p.irq_n=1; p.nmi_n=1; p.abort_n=1;
        p.spi_cs=1; p.spi_clk=0; p.spi_mosi=0; p.CAS_IN=0; p.SD_data=0;
        p.sd_card_detect_n=0; p.sd_spi_miso=1; // QMTECH has no card-detect wire
        p.eval();
        rtl_sdram_bus_init(&pins,0x1000000);
        rtl_vga_bus_init(&pins,0);
        rtl_vga_bus_set_retrace_callback(capture_frame);
    }
    ~Hardware() {
        rtl_vga_bus_set_retrace_callback(nullptr);
        rtl_vga_bus_destroy(); rtl_sdram_bus_destroy(); p.final();
    }
    void check(bool ok,const char* what) const {
        if(!ok) {
            std::cerr<<"CPU diagnostic: edge="<<pins.clock_counter
                <<" addr=$"<<std::hex<<unsigned(p.cpu_address24)
                <<" VPA/VDA="<<unsigned(p.core_vpa)<<"/"<<unsigned(p.core_vda)
                <<" rw="<<unsigned(p.core_rw)<<" data=$"<<unsigned(p.core_rdata)
                <<std::dec<<" ready="<<unsigned(p.cpu_ready)
                <<" done="<<unsigned(p.core_done)
                <<" active="<<active<<" valid="<<valid
                <<" completions="<<completions<<" retired="<<retired
                <<" image="<<image_writes<<" received="<<received
                <<" halt="<<unsigned(p.core_halted)<<" bus_error="<<unsigned(p.cpu_bus_error)
                <<" phase_overrun="<<unsigned(p.phase_overrun)<<" fetch_error="<<unsigned(p.fetch_error)
                <<" underrun="<<unsigned(p.video_underrun)<<"\n";
            if(card) {
                std::cerr<<"SD reads="<<card->reads.size()<<" last:";
                const auto first=card->reads.size()>8 ? card->reads.size()-8 : 0;
                for(auto i=first;i<card->reads.size();++i) std::cerr<<' '<<card->reads[i];
                std::cerr<<"\n";
            }
            std::cerr<<"Recent retired phases (edge, address, kind, byte):\n";
            for(unsigned n=0;n<trace_count;++n) {
                const auto& t=trace[(trace_next+trace.size()-trace_count+n)%trace.size()];
                std::cerr<<t.edge<<" $"<<std::hex<<t.address<<" "
                    <<(!t.valid?"internal":t.m1?"fetch":t.read?"read":"write")
                    <<" $"<<t.data<<std::dec<<"\n";
            }
            throw std::runtime_error(what);
        }
    }
    void check(bool ok,const std::string& what) const {if(!ok) check(false,what.c_str());}
    void check_io() {
        check(bool(p.SPK_OUT)==iou.speaker && bool(p.CAS_OUT)==iou.cassette &&
              bool(p.AN0)==iou.annunciator[0] && bool(p.AN1)==iou.annunciator[1] &&
              bool(p.AN2)==iou.annunciator[2] && bool(p.AN3)==iou.annunciator[3],
              "IO side effect differs from retired valid transactions");
    }
    void begin_cycle() {
        check(!active,"previous CPU phase not retired");
        active=true; valid=p.core_valid; completions=0; value=0;
        memory.clear_transaction();
        check(valid==bool(p.core_vpa||p.core_vda),"CPU validity qualification");
        check(bool(p.core_m1)==bool(p.core_vpa&&p.core_vda),"opcode cache qualifier");
        if(!valid) return;
        check(p.cpu_address24<=0xffff,"nonzero CPU bank");
        req={uint16_t(p.core_addr),bool(p.core_rw),uint8_t(p.core_wdata),bool(p.core_m1)};
        mapping=mmu.predict(req,boot); wanted=mapping.local_data;
        if(mapping.owner==Owner::Memory && req.read) wanted=expected.at(mapping.address);
        if(mapping.owner==Owner::Local && req.read) {
            auto io=iou.read_value(req,p.v_blanking,p.CAS_IN);
            if(io) wanted=io;
        }
    }
    void score_boot() {
        const auto addr=req.address;
        if(entered) {
            if(card) {
                check(addr<0xc0f1||addr>0xc0f3,"SD disk boot/driver used the IOMEM mailbox");
                if(req.read && req.instruction && addr==0xc700) slot7_boot=true;
                if(req.read && req.instruction && addr==0x0801 && slot7_boot) sd_sector_fetch=true;
                if(sd_sector_fetch&&req.read&&req.instruction&&mapping.owner==Owner::Memory)
                    check(written.at(mapping.address),"disk boot executed uninitialized memory");
            }
            return;
        }
        const auto* image=rom_backing_data();
        if(req.read && addr==0xfffc) {
            if(releases) {check(value==image[0xfffc],"downloaded reset vector low");vector_lo=true;}
              else if(!first_fetch) {check(value==uint8_t(boot_prom::base),"PROM vector low");reset_lo=true;}
        }
        if(req.read && addr==0xfffd) {
            if(releases) {check(value==image[0xfffd],"downloaded reset vector high");vector_hi=true;}
            else if(!first_fetch) {check(value==(boot_prom::base>>8),"PROM vector high");reset_hi=true;}
        }
        if(req.read && req.instruction && addr==boot_prom::base && !first_fetch) {
            check(reset_lo&&reset_hi&&value==boot.front(),"reset did not fetch PROM entry");
            first_fetch=true;
        }
        if(!req.read && addr==0xc0f1)
            check(req.data==0x10 && ++requests==1,"BOOT_DOWNLOAD request");
        if(req.read && addr==0xc0f2) {
            check(stream && received<stream->size() && value==(*stream)[received],
                  "unexpected/wrong mailbox data");
            ++received;
        }
        if(req.read && req.instruction && addr==0x0800 && !releases) {
            check(stream && received==stream->size() && image_writes==57344,
                  "handoff before complete image");
            check(std::all_of(handoff_counts.begin(),handoff_counts.end(),
                  [](unsigned n){return n==1;}),"handoff instruction writes");
            handoff_fetch=true;
        }
        if(!req.read && addr==0xc046)
            check(handoff_fetch && ++releases==1,"unexpected overlay release");
        if(req.read && req.instruction && releases &&
           addr==uint16_t(image[0xfffc]|unsigned(image[0xfffd])<<8)) {
            check(vector_lo&&vector_hi&&value==image[addr],"wrong downloaded ROM entry");
            entered=true;
        }
        const auto fail_pc=boot_prom::word_at(boot,boot_prom::nmi_vector);
        if(req.read && req.instruction && addr==fail_pc && !releases)
            check(++fail_fetches<8,"CPU entered boot failure loop");
    }
    void retire_cycle() {
        check(p.cpu_ce && p.cpu_retire,"CPU failed to retire on fixed falling edge");
        ++retired;
        trace[trace_next]={pins.clock_counter,unsigned(p.cpu_address24),
                           valid?unsigned(req.read?value:req.data):0u,
                           valid,bool(p.core_rw),bool(p.core_m1)};
        trace_next=(trace_next+1)%trace.size();
        if(trace_count<trace.size()) ++trace_count;
        if(!valid) {
            check(completions==0 && !p.core_done && !p.core_rdata_valid &&
                  memory.write_commands==0 && memory.cpu_reads.empty(),
                  "internal cycle caused bus transaction");
            ++internal_cycles;
            return;
        }
        check(p.core_valid && p.core_addr==req.address && bool(p.core_rw)==req.read &&
              bool(p.core_m1)==req.instruction && (req.read||p.core_wdata==req.data),
              "CPU request changed before fall");
        check(completions==1,"missing/duplicate CPU completion at fall");
        if(req.read) check(p.core_rdata_valid && p.core_rdata==value,"read not stable at fall");
        if(mapping.owner==Owner::Memory&&!req.read) {
            check(memory.write_commands==1&&memory.byte_writes.size()==1,"physical byte write count");
            const auto& w=memory.byte_writes.front();
            check(w.address==physical(mapping.address)&&w.data==req.data,"physical write address/data");
            expected.at(mapping.address)=req.data;
            written[mapping.address]=true;
            if(w.address>=rom_base&&w.address<rom_base+0x10000) {
                const auto off=w.address-rom_base;
                check(!releases,"ROM write after handoff");
                if(image_offset(off)) {
                    check(w.data==rom_backing_data()[off] && ++image_counts[off]==1,
                          "ROM image byte mismatch/duplicate at "+std::to_string(off));
                    ++image_writes;
                } else check(off<0x1000,"write to excluded ROM region");
            }
            for(unsigned n=0;!releases&&n<handoff.size();++n)
                if(w.address==physical(0x0800+n)) {
                    check(w.data==handoff[n],"handoff physical byte");
                    ++handoff_counts[n];
                }
        } else check(memory.write_commands==0&&memory.byte_writes.empty(),"unexpected physical write");
        if(mapping.owner==Owner::Memory&&req.read) {
            check(memory.cpu_reads.size()<=1,"duplicate physical CPU cache fill");
            for(auto word:memory.cpu_reads)
                check(word==(physical(mapping.address)&~uint32_t(3)),"CPU cache fill address");
        } else check(memory.cpu_reads.empty(),"unexpected CPU physical read");
        if(irq_probe_armed && req.read) {
            if(!p.core_vpb) {
                check(irq_vectors<2,"unexpected additional interrupt vector pull");
                check(req.address==0xfffeu+irq_vectors,"unexpected IRQ vector address");
                check(mapping.owner==Owner::Memory &&
                      mapping.address==0x1fffeu+irq_vectors,"IRQ vector not in AUX0 LC RAM");
                check(value==(irq_vectors==0?0x04:0xfd),"wrong IRQ vector byte");
                ++irq_vectors;
            }
            if(req.instruction&&req.address==0xfd04) ++irq_handler_fetches;
        }
        score_boot();
        mmu.commit(req); iou.commit(req);
        ++bus_cycles;
    }
    void tick() {
        if(driver.before_tick){driver.before_tick();p.eval();}
        const bool rise=p.cpu_rise_ce,fall=p.cpu_fall_ce,ready=p.cpu_ready;
        const bool old_clk=p.cpu_clk,halted=p.core_halted,halt_request=p.core_halt_request;
        const auto old_address=p.cpu_address24;
        const auto old_rw=p.core_rw,old_m1=p.core_m1,old_data=p.core_wdata;
        const auto edge=pins.clock_counter;
        if(p.reset_n) {
            check(!(rise&&fall),"overlapping CPU phase enables");
            check(!ready||p.SD_ready,"CPU ready before SDRAM");
            if(rise) {
                if(rises) check(edge-last_rise==PERIOD,"CPU period");
                last_rise=edge;++rises;
                if(ready&&!halted) begin_cycle();
            }
            if(fall) {
                if(falls) check(edge-last_fall==PERIOD,"CPU fall period");
                last_fall=edge;++falls;
            }
            memory.sample(p,edge);
            raster.sample(p); rtl_vga_bus_process(&pins);
            if(fall&&active) {retire_cycle();active=false;}
            else check(!p.cpu_ce&&!p.cpu_retire,"CPU advanced outside selected fall");
        }
        rtl_sdram_bus_process(&pins);
        p.clk=1;p.eval();p.clk=0;p.eval();++pins.clock_counter;
        if(card) p.sd_spi_miso=card->pins(p.sd_spi_cs_n,p.sd_spi_sclk,p.sd_spi_mosi);
        if(!p.reset_n) return;
        check(!p.cpu_bus_error&&!p.phase_overrun&&!p.fetch_error&&!p.video_underrun,
              "CPU/SDRAM/VGA sticky error");
        check(bool(p.cpu_clk)==(rise?true:fall?false:old_clk),"physical CPU clock cadence");
        if(p.core_done) {
            check(active&&valid&&++completions==1,"orphan/duplicate CPU response");
            value=p.core_rdata;
            check(bool(p.core_rdata_valid)==req.read,"CPU response validity");
            if(req.read&&wanted) check(value==*wanted,"CPU read value");
            latest_response=std::max(latest_response,edge-last_rise);
        }
        if(active&&!valid) check(!p.core_done&&!p.core_rdata_valid,"internal response leaked");
        if(halted&&p.core_halted) {
            check(p.cpu_address24==old_address&&p.core_rw==old_rw&&p.core_m1==old_m1&&
                  p.core_wdata==old_data,"halted CPU request changed");
            check(!p.core_valid&&!p.core_done&&!p.core_rdata_valid,"CPU bus active during DMA");
        }
        if(!halted&&p.core_halted) {check(fall&&halt_request,"unsafe halt boundary");++halt_edges;}
        if(halted&&!p.core_halted) {check(fall&&!halt_request,"unsafe resume boundary");++resume_edges;}
        if(!allow_halt) check(!p.core_halt_request&&!p.core_halted,"unexpected DMA halt");
        if(fall) check_io();
    }
    void period() {for(unsigned n=0;n<PERIOD;++n) tick();}
    void start() {
        for(unsigned n=0;n<40;++n) tick();
        check(!p.cpu_ready&&!p.cpu_retire&&!p.core_done,"CPU active during reset");
        p.reset_n=1;p.eval();
        while(!p.cpu_ready&&pins.clock_counter<CLOCK_HZ/100) tick();
        check(p.cpu_ready&&p.SD_ready,"SDRAM startup timeout");
    }
    void wait_request() {
        for(unsigned n=0;n<20000&&!requests;++n) period();
        check(first_fetch&&requests==1&&internal_cycles>0,"PROM bootstrap did not request ROM");
    }
    void screen() {
        const std::string msg="1ST BOOT - WAIT";
        check(iou.text&&!iou.col80&&!iou.altchar&&!iou.mixed&&!mmu.page2&&!mmu.hires,"boot text mode");
        for(unsigned n=0;n<msg.size();++n)
            check(expected[0x400+n]==uint8_t(msg[n]|0x80),"boot message physical RAM");
        std::ifstream font_stream(INTEGRATION_CHAR_ROM);
        // Use the canonical 4 KiB character ROM type, including ALTCHAR.
        video::Font font{};
        unsigned byte;
        for(auto& glyph:font) {
            check(bool(font_stream>>std::hex>>byte)&&byte<=255,"character ROM");
            glyph=uint8_t(byte);
        }
        check(!(font_stream>>byte),"extra character ROM bytes");
        unsigned errors=0;
        for(unsigned y=0;y<video::height;++y) for(unsigned x=0;x<video::width;++x) {
            uint16_t want=0;
            if(x>=video::left&&x<video::left+video::image_width&&
               y>=video::top&&y<video::top+video::image_height) {
                const unsigned col=(x-video::left)/14,line=(y-video::top)/2;
                const uint8_t c=line<8&&col<msg.size()?uint8_t(msg[col]|0x80):uint8_t(0xa0);
                const unsigned glyph=(c>=0xc0?3:2)*512+(c&63)*8+line%8;
                if(font[glyph]&(1u<<(((x-video::left)/2)%7))) want=0xf79e;
            }
            for(unsigned dy=0;dy<2;++dy) for(unsigned dx=0;dx<2;++dx) {
                const auto got=captured[(2*y+dy)*SDL_SCREEN_WIDTH+2*x+dx];
                if(got!=want) {
                    if(errors<8) std::cerr<<"Boot VGA "<<x<<","<<y<<" expected="
                        <<std::hex<<want<<" actual="<<got<<std::dec<<"\n";
                    ++errors;
                }
            }
        }
        check(!errors,"boot VGA pixel mismatches="+std::to_string(errors));
    }
    void report(const std::string& name) {
        check(memory.cas==INTEGRATION_CAS_LATENCY&&memory.refreshes>0&&memory.reads>0,"SDRAM observations");
        std::cout<<"PASS hardware_cpu "<<name<<" "<<CLOCK_HZ<<" Hz CAS "<<memory.cas
                 <<" CPU retire="<<retired<<" valid="<<bus_cycles<<" internal="<<internal_cycles
                 <<" latest_response="<<latest_response<<"/"<<HALF-1
                 <<" ROM bytes="<<image_writes<<" RX="<<received
                 <<" halt/resume="<<halt_edges<<"/"<<resume_edges
                 <<" refreshes="<<memory.refreshes<<" max gap="<<memory.max_gap
                 <<" frames="<<raster.frames<<"\n";
    }
};

void reset_screen(Hardware& h) {
    h.wait_request();
    const auto target=h.raster.frames+2;
    for(unsigned n=0;n<3*FRAME_CLOCKS/PERIOD && h.raster.frames<target;++n) h.period();
    h.check(h.raster.frames==target,"two settled boot frames");
    h.screen();
    h.check(!h.releases&&h.mmu.boot&&h.received==0,"boot unexpectedly progressed without service");
}

void download(Hardware& h) {
    const auto good=response();
    h.stream=&good;
    DownloadService service(h.driver,good,256);
    for(unsigned n=0;n<max_cycles&&!h.entered;++n) {
        service.advance();
        for(unsigned edge=0;edge<PERIOD&&!h.entered;++edge) h.tick();
    }
    h.check(h.entered&&h.first_fetch&&h.requests==1&&service.requests==1&&
            h.releases==1&&h.received==good.size()&&service.sent==good.size()&&
            h.image_writes==57344,"incomplete autonomous download");
    for(auto r:ranges) for(unsigned off=r.first;off<r.first+r.second;++off)
        h.check(h.image_counts[off]==1&&h.expected[rom_base+off]==rom_backing_data()[off],
                "ROM image count/data");
    for(unsigned off=0x3000;off<0x4000;++off)
        h.check(h.expected[rom_base+off]==0xa0,"reserved slot 3 overwritten");
    h.check(h.mmu.aux==0&&!h.mmu.altzp&&!h.mmu.ramrd&&!h.mmu.ramwr&&
            !h.mmu.lc_write&&!h.mmu.lc_read&&!h.mmu.boot,"handoff mapping");
    h.check(h.raster.frames>1,"no complete boot raster during download");
    h.screen();
    service.spi.hold(true,false);
    h.stream=nullptr;
}

std::vector<uint8_t> media_file(const char* path) {
    std::ifstream f(path,std::ios::binary);
    require(bool(f),"cannot open SD integration fixture");
    return {std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>()};
}

std::string disk_screen(const Hardware& h) {
    std::string text;
    const unsigned page=h.mmu.page2&&!h.mmu.store80 ? 0x0800 : 0x0400;
    auto cell=[&](unsigned address) {
        const auto ch=h.expected[address]&0x7f;
        return ch<0x20 || ch==0x7f ? ' ' : char(ch);
    };
    for(unsigned row=0;row<24;++row) {
        const unsigned base=page+(row&7)*0x80+(row>>3)*0x28;
        for(unsigned col=0;col<40;++col) {
            if(h.iou.col80) text+=cell(base+col+0x10000);
            text+=cell(base+col);
        }
        text+='\n';
    }
    return text;
}

void sd_boot(Hardware& h,bool high_capacity,bool prodos_image) {
    const auto* rom=rom_backing_data()+0x7000;
    h.check(rom[1]==0x20&&rom[3]==0&&rom[5]==3&&rom[0xfe]==0x9f,"SD slot ROM signature");
    auto& card=h.card.emplace(high_capacity);
    using Card=SdCardModel;
    constexpr auto d1=Card::drive1,d2=Card::drive2;
    if(prodos_image) {
        card.drive1_image=media_file(INTEGRATION_PRODOS_DISK);
        h.check(card.drive1_image.size()>=3*512,"short ProDOS disk fixture");
    } else {
        const auto probe=media_file(INTEGRATION_SD_PROBE_BIN);
        h.check(probe.size()==512,"synthetic boot sector size");
        std::copy(probe.begin(),probe.end(),card.sectors[d1].begin());
        for(const auto& [lba,blocks]:std::array<std::pair<uint32_t,unsigned>,2>{{{d1,65535},{d2,16384}}}) {
            auto& header=card.sectors[lba+2];
            header[4]=0xf1; header[0x29]=uint8_t(blocks); header[0x2a]=uint8_t(blocks>>8);
        }
        auto& payload=card.sectors[d1+65534];
        for(unsigned i=0;i<payload.size();++i) payload[i]=uint8_t(0x31+(i^i>>8)*3);
        payload.back()=0x62;
        card.sectors[d1+65535].fill(0xe1);
        card.sectors[d2+65535].fill(0xe2);
        card.sectors[Card::partition2].fill(0xfa);
    }
    download(h);
    const unsigned limit=prodos_image ? 2'000'000 : 300'000;
    for(unsigned n=0;n<limit;++n) {
        h.period();
        if(prodos_image) {
            if(h.sd_sector_fetch && !(n%2048)) {
                const auto screen=disk_screen(h);
                if(screen.find("APPLEWORKS")!=std::string::npos &&
                   screen.find("RETURN: Select")!=std::string::npos) {
                    h.check(card.reads.size()>=4&&card.reads[0]==0&&card.reads[1]==d1&&card.writes.empty(),
                            "unexpected ProDOS initial sector traffic");
                        h.check(h.expected[0xbf1e]==rom[0xff]&&h.expected[0xbf1f]==0xc7&&
                            h.expected[0xbf2e]==rom[0xff]&&h.expected[0xbf2f]==0xc7,
                            "ProDOS did not install both drive vectors");
                    return;
                }
            }
        } else {
            if(h.expected[0x0320]==0x37) card.sectors[0][450]=0x0c;
            const auto marker=h.expected[0x0310];
            h.check(marker!=0xee,"boot-sector diagnostic failed with A="+std::to_string(h.expected[0x031f]));
            if(marker==0xd7) break;
        }
    }
    if(prodos_image) {
        std::cerr<<disk_screen(h);
        h.check(false,"real ProDOS disk did not reach its startup selector");
    }
    h.check(h.slot7_boot&&h.sd_sector_fetch&&h.expected[0x0310]==0xd7,
            "slot 7 did not boot/execute disk sector");
    const std::array<uint8_t,14> result{0x70,0xff,0xff,0,0x40,0x31,0x62,0x31,0x62,
                                        0x27,0x27,0x55,0xaa,0x28};
    h.check(std::equal(result.begin(),result.end(),h.expected.begin()+0x0311),"SD diagnostic result");
    const std::vector<uint32_t> expected_lbas{0,d1,0,d1+2,0,d2+2,0,d1+65534,0,
                                              0,d2+65534,0,0,0,0};
    h.check(card.reads==expected_lbas && card.writes==std::vector<uint32_t>{d2+65534},
            "wrong SD media LBAs, raw bypass or padding protection");
    h.check(card.sectors.at(d1+65534)==card.sectors.at(d2+65534),"SD drive-2 sector read/write parity");
    for(const auto& [lba,fill]:std::array<std::pair<uint32_t,uint8_t>,3>{{
            {d1+65535,0xe1},{d2+65535,0xe2},{Card::partition2,0xfa}}})
        h.check(std::all_of(card.sectors.at(lba).begin(),card.sectors.at(lba).end(),
                   [fill](uint8_t b){return b==fill;}),"SD write escaped the usable ProDOS blocks");
    h.check(high_capacity ? !card.set_block_length : card.set_block_length!=0,
            "CMD16 issued on wrong capacity mode");
}

// Load a synthetic sector using the production slot-7 path, then assert
// the real SPI interrupt source. Test only emulation-mode bank-zero IRQ,
// with Multiscribe's AUX0 language-card vector configuration.
void irq_lc(Hardware& h) {
    auto& card=h.card.emplace(true);
    const auto probe=media_file(INTEGRATION_IRQ_PROBE_BIN);
    h.check(probe.size()==512,"IRQ diagnostic boot sector size");
    std::copy(probe.begin(),probe.end(),card.sectors[SdCardModel::drive1].begin());
    download(h);
    for(unsigned n=0;n<300000 && !(h.sd_sector_fetch&&h.expected[0x0310]==0xa5);++n)
        h.period();
    h.check(h.sd_sector_fetch&&h.expected[0x0310]==0xa5,"IRQ probe did not boot");
    h.check(h.mmu.altzp&&h.mmu.lc_read&&h.mmu.lc_write&&h.mmu.aux==0,
            "IRQ probe LC setup");
    h.check(h.expected[0x1fffe]==0x04&&h.expected[0x1ffff]==0xfd,
            "IRQ probe AUX vector installation");
    const auto progress=h.expected[0x0312];
    for(unsigned n=0;n<64;++n) h.period();
    h.check(h.expected[0x0312]!=progress&&h.expected[0x0311]==0,
            "foreground did not run before IRQ");
    h.irq_probe_armed=true;
    SpiController spi(h.driver);
    h.check(spi.exchange(19,1).samples==14,"IRQ assert SPI frame");
    for(unsigned n=0;n<10000&&h.expected[0x0311]==0;++n) h.period();
    h.check(h.expected[0x0311]==0x5a,"IRQ handler not reached or stack/status incorrect");
    h.check(h.irq_vectors==2&&h.irq_handler_fetches==1,"IRQ vector/handler fetch sequence");
    const auto stopped=h.expected[0x0312];
    h.check(spi.exchange(19,0).samples==14,"IRQ release SPI frame");
    for(unsigned n=0;n<10000&&h.expected[0x0312]==stopped;++n) h.period();
    h.check(h.expected[0x0312]!=stopped&&h.expected[0x0311]==0x5a,
            "RTI did not restore foreground and AUX stack");
    for(unsigned n=0;n<64;++n) h.period();
    h.check(h.expected[0x0311]==0x5a&&h.irq_vectors==2&&h.irq_handler_fetches==1,
            "IRQ repeated after release or stack corrupted");
    std::cout<<"AUX LC IRQ $FFFE/$FFFF -> $FD04; handler, status, stack and RTI verified\n";
}

// Actual SPI DMA request, automatic RTL halt acknowledgement, physical
// byte write and read, idle/freeze and automatic resume. The host cannot
// set core_halted, even in the test.
void dma(Hardware& h) {
    constexpr unsigned CONTROL=9,LO=10,HI=11,BANK=12,DATA_IN=13,DATA_OUT=15,STATUS=16;
    constexpr uint8_t HALT=1,MEM=2,READ=16,WRITE=32;
    h.wait_request();
    h.allow_halt=true;
    SpiController spi(h.driver);
    auto frame=[&](unsigned sel,uint8_t data=0) {
        const auto r=spi.exchange(sel,data,6,14,true);
        h.check(r.samples==14,"SPI frame length");
        return r.data;
    };
    auto status=[&](){
        const unsigned s=frame(STATUS);
        h.check(!(s&0x88),"DMA status error/fault");
        return s;
    };
    auto await=[&](unsigned mask,unsigned want) {
        for(unsigned i=0;i<32;++i) if((status()&mask)==want) return;
        h.check(false,"DMA ownership/completion timeout");
    };
    frame(CONTROL,HALT|MEM);
    await(0x33,0x31);
    h.check(h.p.core_halted&&h.halt_edges==1,"CPU did not acknowledge DMA halt");
    const auto retired=h.retired,writes=h.memory.writes,reads=h.memory.cpu_read_commands;
    for(unsigned n=0;n<8;++n) h.period();
    h.check(h.retired==retired&&h.memory.writes==writes&&h.memory.cpu_read_commands==reads,
            "halted CPU generated a transfer");
    auto stage=[&](uint32_t addr,uint8_t data) {
        frame(LO,uint8_t(addr));frame(HI,uint8_t(addr>>8));frame(BANK,uint8_t(addr>>16));
        frame(DATA_IN,data);
    };
    stage(0x0300,0x5a);
    h.memory.clear_transaction();
    frame(CONTROL,HALT|MEM|WRITE);await(0x77,0x71);
    h.check(h.memory.write_commands==1&&h.memory.byte_writes.size()==1&&
            h.memory.byte_writes[0].address==physical(0x0300)&&h.memory.byte_writes[0].data==0x5a,
            "DMA physical write");
    h.expected[0x0300]=0x5a;
    auto rd=[&](uint32_t addr,uint8_t wanted) {
        stage(addr,0);h.memory.clear_transaction();
        frame(CONTROL,HALT|MEM|READ);await(0x77,0x35);
        h.check(frame(DATA_OUT)==wanted&&h.memory.write_commands==0&&
                h.memory.cpu_reads.size()<=1,"DMA readback");
        for(auto word:h.memory.cpu_reads)
            h.check(word==(physical(addr)&~uint32_t(3)),"DMA read physical address");
    };
    rd(0x0300,0x5a);rd(0x0400,uint8_t('1'|0x80));
    h.check(h.retired==retired,"halted CPU retired during DMA");
    frame(CONTROL,0);await(0x33,0);
    for(unsigned n=0;n<32&&h.retired==retired;++n) h.period();
    h.check(!h.p.core_halted&&h.resume_edges==1&&h.retired>retired,"CPU did not resume");
    for(unsigned n=0;n<64;++n) h.period();
    h.check(h.requests==1&&!h.releases&&h.mmu.boot,"halt/resume corrupted boot");
    h.allow_halt=false;
}
} // namespace

int main(int argc,char** argv) {
    Verilated::commandArgs(argc,argv);
    Verilated::threadContextp()->threads(1);
    const std::string name=argc==2?argv[1]:"";
    try {
        const bool sd_test=name=="sd_boot_sdhc"||name=="sd_boot_sdsc"||name=="sd_prodos_image"||name=="cpu_irq_lc";
        prepare_image(sd_test?INTEGRATION_SD_SLOT_BIN:INTEGRATION_SLOT7_BIN);
        Hardware h;h.start();
        if(name=="cpu_reset") reset_screen(h);
        else if(name=="cpu_dma") dma(h);
        else if(name=="cpu_boot") download(h);
        else if(name=="cpu_irq_lc") irq_lc(h);
        else if(sd_test) sd_boot(h,name!="sd_boot_sdsc",name=="sd_prodos_image");
        else throw std::runtime_error("unknown hardware CPU case");
        h.report(name);
        return 0;
    } catch(const std::exception& e) {
        std::cerr<<"FAIL hardware_cpu "<<name<<": "<<e.what()<<"\n";
        return 1;
    }
}
