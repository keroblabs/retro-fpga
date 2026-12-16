// Phase 6C-5: included inside main.cpp's private namespace so the same
// Harness, Dma and VGA pin observer are used. Protocol service and CPU
// execution contract adapted from accepted apple_system/verification/
// source/phase5.cpp; actual CPU and production ROM producer are linked
// unchanged. No backing-memory pointer or CPU PC injection exists here.
namespace boot_integration {
constexpr uint32_t rom_base=0x100000;
constexpr std::array<std::pair<unsigned,unsigned>,6> ranges{{
    {0x1000,0x1000},{0x2000,0x1000},{0x4000,0x4000},
    {0x8000,0x4000},{0xc000,0x1000},{0xd000,0x3000}
}};
constexpr std::array<uint8_t,6> handoff{0x9c,0x46,0xc0,0x6c,0xfc,0xff};
constexpr unsigned max_cycles=8000000;
void require(bool ok,const std::string& what) {
    if(!ok) throw std::runtime_error(what);
}
bool image_offset(unsigned off) {
    for(auto r:ranges) if(off>=r.first && off<r.first+r.second) return true;
    return false;
}
void prepare_image() {
    // Same production sources as the controller: fixed Apple ROM plus XA
    // slot 7 image. No bytes go into the simulated backing memory here.
    auto* slot=rom_backing_slot_buffer(7);
    require(slot!=nullptr,"slot 7 buffer");
    std::ifstream f(INTEGRATION_SLOT7_BIN,std::ios::binary);
    require(bool(f),"cannot open assembled slot 7 image");
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)),{});
    require(!bytes.empty() && bytes.size()<=ROM_SLOT_SIZE,"slot 7 image size");
    std::fill(slot,slot+ROM_SLOT_SIZE,0);
    std::copy(bytes.begin(),bytes.end(),slot);
    rom_backing_init();
    require(rom_backing_data()!=nullptr,"production ROM image unavailable");
}
std::vector<uint8_t> response() {
    rom_download_stream_t stream{};
    require(rom_download_stream_init(&stream),"production stream init");
    std::vector<uint8_t> bytes{0x60,0,0xe0,0x13};
    uint8_t v=0;
    while(rom_download_stream_next(&stream,&v)) bytes.push_back(v);
    require(bytes.size()==57367 && bytes.back()==0,"production stream size/end");
    return bytes;
}

// Controller service based EXCLUSIVELY on SPI MISO status, never CPU
// addresses, PC, reference state, or directly injected mailbox values.
// The CPU runs continuously while frames are in progress.
class DownloadService {
public:
    DownloadService(Driver& d,const std::vector<uint8_t>& data,unsigned delay)
        :spi(d),bytes(data),initial_delay(delay) {}
    SpiController spi;
    const std::vector<uint8_t>& bytes;
    size_t sent=0;
    unsigned requests=0, frames=0;
    void advance() {
        if(spi.busy()) return;
        if(active) {
            const auto reply=spi.completed_reply();
            require(reply.samples==14,"download SPI frame length");
            ++frames;
            if(kind==0 && (reply.status&1)) {
                require(reply.data==0x10 && requests==0,"unexpected boot opcode");
                ++requests;
            }
            if(kind==1) {
                require(!(reply.status&2),"RX was occupied during send");
                ++sent;
            }
            available=!(reply.status&2);
            active=false;
            // The status of a write frame was sampled before its commit.
            // Always poll again before sending another byte.
            if(kind==1) available=false;
        }
        if(requests==0) {
            launch(0,0);
        } else if(initial_delay) {
            --initial_delay;
        } else if(sent<bytes.size()) {
            if(available) launch(1,bytes[sent]);
            else launch(5,0);
        }
    }
private:
    unsigned initial_delay,kind=0;
    bool active=false,available=false;
    void launch(unsigned selector,uint8_t value) {
        kind=selector;active=true;
        // Jittered safe SPI clock, continuous CPU cadence.
        spi.start(selector,value,4+(frames%3),14,0,true,true);
    }
};

struct BootResult {
    unsigned steps=0, requests=0, releases=0, image_writes=0;
    bool entered=false, failed=false;
    std::vector<uint8_t> received;
    std::array<unsigned,65536> writes{};
    std::array<unsigned,6> handoff_writes{};
};
enum class Stop { Complete, FailLoop, Wait, Partial };

BootResult execute(Harness& d,const std::vector<uint8_t>& stream,Stop stop,
                   unsigned delay=0,unsigned partial=0) {
    // Partial interruption is defined within the first data record:
    // four envelope bytes, three header bytes, then completed image writes.
    if(stop==Stop::Partial)
        require(partial>7 && partial<=7+0x1000,"invalid partial boot byte count");
    BootResult result;
    DownloadService service(d.spi_driver,stream,delay);
    rtl_access_t cpu{};
    rtl_init_65816(&cpu);
    cpu.cpu_real_time=FALSE;
    const auto* image=rom_backing_data();
    const uint16_t entry=uint16_t(image[0xfffc] | unsigned(image[0xfffd])<<8);
    const uint16_t fail_pc=uint16_t(d.boot_rom[250] | unsigned(d.boot_rom[251])<<8);
    unsigned fail_fetches=0, last_progress=0;
    bool reset_lo=false,reset_hi=false,first_boot_fetch=false;
    bool handoff_fetch=false,vector_lo=false,vector_hi=false;
    // The harness already checks one real WRITE command, one DQM lane,
    // physical address and data per retired CPU write. Independently
    // classify the sampled physical write against the production image.
    auto observe_write=[&](const MemoryMonitor::Write& req) {
        const auto a=req.address;
        if(a>=rom_base && a<rom_base+65536) {
            const unsigned off=a-rom_base;
            require(!result.releases,"write into protected ROM after handoff");
            if(image_offset(off)) {
                require(req.data==image[off],"download byte mismatch at offset "+std::to_string(off));
                require(++result.writes[off]==1,"duplicate ROM data write");
                ++result.image_writes;
            } else require(off<0x1000,"write to excluded ROM region");
        }
        for(unsigned i=0;i<handoff.size();++i) {
            if(a==2*(0x0800+i)+1) {
                require(req.data==handoff[i],"physical MAIN handoff instruction byte");
                ++result.handoff_writes[i];
            }
        }
    };
    {
        for(unsigned step=0;step<max_cycles;++step) {
            service.advance();
            const auto prior=cpu.exec_state;
            rtl_cpu_execute(&cpu);
            require(cpu.cpu_halt==CPU_HALT_NONE,"software CPU halted unexpectedly");
            const bool read=cpu.instr_state==Instr_State_BusRead;
            const bool write=cpu.instr_state==Instr_State_BusWrite;
            const bool fetch=read && prior==Exec_State_Fetch;
            if(read || write) {
                require(cpu.addr_req<=0xffff,"CPU left 16-bit address space");
                const uint16_t address=uint16_t(cpu.addr_req);
                const uint8_t data=uint8_t(cpu.data_xfer);
                // The existing CPU model generates the request. All bytes
                // returned to it come from the integrated RTL pins.
                const auto value=d.access({address,read,data,fetch});
                if(read) cpu.data_xfer=value;
                if(write)
                    for(const auto& w:d.memory.byte_writes) observe_write(w);
                if(read && address==0xfffc) {
                    if(result.releases) {require(value==image[0xfffc],"downloaded vector low");vector_lo=true;}
                    else if(!first_boot_fetch) {require(value==0,"PROM reset vector low");reset_lo=true;}
                }
                if(read && address==0xfffd) {
                    if(result.releases) {require(value==image[0xfffd],"downloaded vector high");vector_hi=true;}
                    else if(!first_boot_fetch) {require(value==0xff,"PROM reset vector high");reset_hi=true;}
                }
                if(fetch && address==0xff00 && !first_boot_fetch) {
                    require(reset_lo && reset_hi,"boot did not execute reset vector");
                    first_boot_fetch=true;
                }
                if(write && address==0xc0f1) {
                    require(data==0x10 && ++result.requests==1,"CPU must request BOOT_DOWNLOAD exactly once");
                }
                if(read && address==0xc0f2) {
                    const auto i=result.received.size();
                    require(i<stream.size() && value==stream[i],"IOMEM byte mismatch at "+std::to_string(i));
                    result.received.push_back(value);
                    last_progress=step;
                }
                if(fetch && address==0x0800) {
                    require(result.received.size()==57367 && result.image_writes==57344,
                            "handoff before complete download");
                    require(std::all_of(result.handoff_writes.begin(),result.handoff_writes.end(),
                                        [](unsigned n){return n==1;}),"handoff writes not exactly once");
                    handoff_fetch=true;
                }
                if(write && address==0xc046) {
                    require(handoff_fetch && ++result.releases==1,"invalid overlay release");
                }
                if(fetch && result.releases && address==entry) {
                    require(vector_lo && vector_hi,"handoff did not use downloaded vector");
                    require(value==image[entry],"first downloaded ROM opcode");
                    result.entered=true;
                }
                if(fetch && !result.releases && address==fail_pc) {
                    if(++fail_fetches>=8) result.failed=true;
                }
            } else {
                // The software core's internal cycle has no external bus
                // request. Keep the clock running with a benign RAM read;
                // no I/O address or result is invented for CPU execution.
                d.rd(0x0200);
            }
            rtl_cpu_complete(&cpu);
            result.steps=step+1;
            if(result.entered || result.failed) break;
            if(stop==Stop::Partial && result.received.size()>=partial &&
               result.image_writes==partial-7) break;
            if(stop==Stop::Wait && result.received.size()==stream.size() &&
               step-last_progress>=2000) break;
        }
    }
    require(first_boot_fetch,"CPU never fetched reset entry $FF00");
    require(result.requests==1,"CPU BOOT_DOWNLOAD request count="+std::to_string(result.requests));
    require(service.requests==1,"SPI BOOT_DOWNLOAD request count="+std::to_string(service.requests));
    require(result.steps<max_cycles,"boot exceeded CPU-cycle budget");
    if(stop==Stop::Complete) {
        require(result.entered && !result.failed && result.releases==1,"boot did not enter downloaded ROM");
        require(result.received==stream && result.image_writes==57344,"incomplete production image");
        const auto& bytes=d.expected; // assertion scoreboard, not model storage
        for(auto r:ranges) for(unsigned i=r.first;i<r.first+r.second;++i)
            require(bytes[rom_base+i]==image[i] && result.writes[i]==1,
                    "final ROM mismatch at "+std::to_string(i));
        for(unsigned i=0x3000;i<0x4000;++i)
            require(bytes[rom_base+i]==0xa0,"reserved slot 3 modified");
        const std::string msg="1ST BOOT - WAIT";
        for(unsigned i=0;i<msg.size();++i)
            require(bytes[0x400 + i]==uint8_t(msg[i]|0x80),"boot screen text mismatch");
        require(d.mmu.aux==0 && !d.mmu.altzp && !d.mmu.ramrd &&
                !d.mmu.ramwr && !d.mmu.lc_write && !d.mmu.lc_read,
                "handoff mapping not restored");
        require(cpu.regs.e && cpu.regs.a.b==0 && cpu.regs.x.b==0 && cpu.regs.y.b==0 &&
                cpu.regs.sp.w==0x01fc && (cpu.regs.p.b&0xcf)==0x04,
                "handoff CPU reset register contract");
    } else {
        require(!result.entered && !result.releases && d.mmu.boot,"failed/partial boot released overlay");
        if(stop==Stop::FailLoop) require(result.failed,"malformed response did not enter fail loop");
        else require(!result.failed,"valid partial stream entered fail loop");
        if(stop==Stop::Wait) require(result.received==stream,"truncated prefix not fully consumed");
        if(stop==Stop::Partial) {
            require(result.received.size()==partial,"partial stop count");
            require(result.image_writes==partial-7,"partial image write count");
        }
        require(d.rd(0xff00,true,0)==d.boot_rom[0],"overlay lost on failure/partial boot");
    }
    service.spi.hold(true,false); // cancel only external service schedule
    d.p.spi_cs=1; d.p.spi_clk=0; d.p.spi_mosi=0; d.p.eval();
    std::cout<<"Boot: CPU cycles="<<result.steps<<" SPI frames="<<service.frames
             <<" RX="<<result.received.size()<<" image writes="<<result.image_writes
             <<" release="<<result.releases<<" entry="<<result.entered
             <<" fail_loop="<<result.failed<<"\n";
    return result;
}

void screen(Harness& h) {
    // Bootstrap writes the message but does not clear the screen. Initial
    // SDRAM is A0 and both glyph classes here are non-flashing. Check the
    // complete settled 640x480 output, including border, against the
    // independent character ROM layout from video_reference.cpp.
    const std::string message="1ST BOOT - WAIT";
    const auto font=load_font(h);
    require(h.iou.text && !h.iou.col80 && !h.iou.altchar && !h.iou.mixed &&
            !h.mmu.page2 && !h.mmu.hires,"bootstrap screen mode");
    advance_video(h,2);
    unsigned errors=0;
    for(unsigned y=0;y<video::height;++y) for(unsigned x=0;x<video::width;++x) {
        uint16_t want=0;
        if(x>=video::left && x<video::left+video::image_width &&
           y>=video::top && y<video::top+video::image_height) {
            const unsigned col=(x-video::left)/14, line=(y-video::top)/2;
            const uint8_t ch=line<8 && col<message.size() ?
                uint8_t(message[col]|0x80) : uint8_t(0xa0);
            const unsigned glyph=(ch>=0xc0?3:2)*512+(ch&63)*8+line%8;
            const unsigned bit=((x-video::left)/2)%7;
            if(font[glyph]&(1u<<bit)) want=0xf79e;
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
    require(!errors,"bootstrap VGA mismatch count="+std::to_string(errors));
    ++h.checked_frames; h.checked_pixels+=video::width*video::height;
    std::cout<<"Boot VGA: 307200 pixels, four samples each, zero mismatches\n";
}

void protection_and_readback(Harness& h) {
    // Post-handoff bank-15 CPU access aliases AUX0; LC writes must not
    // touch protected backing. The existing harness independently
    // checks every sampled physical write and its DQM/address.
    h.wr(0xc073,15); h.wr(0xc005); h.wr(0xc009);
    h.wr(0x1000,0x7b);
    h.rd(0xc081); h.rd(0xc081); h.wr(0xd000,0x3a);
    h.rd(0xc089); h.rd(0xc089); h.wr(0xd000,0x17);
    h.rd(0xc082);
    h.wr(0xc004); h.wr(0xc008); h.wr(0xc073,0);
    Dma a(h);
    a.halt(MEMORY);
    a.stage(rom_base+0x1000,0x99);
    a.reject(HALT|MEMORY|WRITE); a.clear();
    // Full physical readback through the real DMA interface, including
    // the untouched slot-3 hole. INC follows the accepted ABI; the
    // first access stages the address, each later access increments.
    // Readback starts with a cold data cache for these ROM ranges:
    // receiver wrote them (write-invalidate) and read PROM, not SDRAM.
    const auto* image=rom_backing_data();
    unsigned count=0;
    for(unsigned off=0x1000;off<0x10000;++off) {
        const auto got=a.direct(rom_base+off,true,0,off==0x1000?0:INC);
        const uint8_t want=image_offset(off)?image[off]:uint8_t(0xa0);
        require(got==want,"physical ROM readback offset "+std::to_string(off));
        ++count;
    }
    a.resume();
    require(count==61440,"ROM readback length");
    std::cout<<"ROM readback: "<<count<<" bytes (57344 image + 4096 reserved), post-boot protection verified\n";
}

void run(Harness& h,const std::string& name) {
    prepare_image();
    const auto good=response();
    h.begin_transactions();
    if(name=="boot_download") {
        execute(h,good,Stop::Complete,256);
        screen(h);
        protection_and_readback(h);
    } else if(name=="boot_truncated") {
        auto prefix=good; prefix.resize(4+3+256);
        const auto partial=execute(h,prefix,Stop::Wait);
        require(partial.image_writes==256,"truncated prefix write count");
        screen(h);
        // Read retained prefix and untouched remainder via actual SPI
        // DMA without releasing PROM or changing boot mapping.
        Dma a(h); a.halt(MEMORY);
        for(unsigned i=0;i<512;++i) {
            const auto got=a.direct(rom_base+0x1000+i,true,0,i?INC:0);
            require(got==(i<256?rom_backing_data()[0x1000+i]:0xa0),
                    "truncated physical prefix/tail");
        }
        a.resume();
        require(h.rd(0xfffc,true,0)==0 && h.rd(0xfffd,true,0)==0xff,
                "truncated boot lost PROM vector");
    } else if(name=="boot_reset_retry") {
        constexpr unsigned partial_data=512;
        const auto interrupted=execute(h,good,Stop::Partial,0,4+3+partial_data);
        require(interrupted.image_writes==partial_data,"interrupted write count");
        // Reset the actual system and software CPU while keeping SDRAM.
        // Verify retained prefix through real DMA before fresh download.
        h.reboot();
        {
            Dma a(h); a.halt(MEMORY);
            for(unsigned i=0;i<partial_data;++i)
                require(a.direct(rom_base+0x1000+i,true,0,i?INC:0)==
                        rom_backing_data()[0x1000+i],"interrupted physical prefix");
            a.resume();
        }
        execute(h,good,Stop::Complete,64);
        screen(h);
        protection_and_readback(h);
    } else throw std::runtime_error("unknown integrated boot case");
}
} // namespace boot_integration
