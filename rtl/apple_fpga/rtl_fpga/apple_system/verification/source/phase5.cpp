#include "phase5.h"
#include "cpu_bus.h"
#include "spi_controller.h"
#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <vector>
#include <utility>

extern "C" {
#include "rtl_cpu_65816.h"
#include "rom_download_stream.h"
}
// The disassembler's optional debug buffer is normally provided by the UI.
extern "C" { char debug_temp_string[4096]={}; }

namespace {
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
    std::ifstream f(SYSTEM_SLOT7_BIN,std::ios::binary);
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

BootResult execute(Driver& d,const std::vector<uint8_t>& stream,Stop stop,
                   unsigned delay=0,unsigned partial=0) {
    // Partial interruption is defined within the first data record:
    // four envelope bytes, three header bytes, then completed image writes.
    if(stop==Stop::Partial)
        require(partial>7 && partial<=7+0x1000,"invalid partial boot byte count");
    BootResult result;
    DownloadService service(d,stream,delay);
    rtl_access_t cpu{};
    rtl_init_65816(&cpu);
    cpu.cpu_real_time=FALSE;
    const auto* image=rom_backing_data();
    const uint16_t entry=uint16_t(image[0xfffc] | unsigned(image[0xfffd])<<8);
    const uint16_t fail_pc=boot_prom::word_at(d.boot_rom,boot_prom::nmi_vector);
    unsigned fail_fetches=0, last_progress=0;
    bool reset_lo=false,reset_hi=false,first_boot_fetch=false;
    bool handoff_fetch=false,vector_lo=false,vector_hi=false;
    d.observe_memory=[&](const MemoryRequest& req) {
        if(req.read) return;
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
        if(a>=0x0800 && a<0x0806) {
            require(req.data==handoff[a-0x0800],"handoff instruction byte");
            ++result.handoff_writes[a-0x0800];
        }
    };
    try {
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
                // returned to it come from Driver's actual RTL response.
                const auto value=d.access({address,read,data,fetch});
                if(read) cpu.data_xfer=value;
                if(read && address==0xfffc) {
                    if(result.releases) {require(value==image[0xfffc],"downloaded vector low");vector_lo=true;}
                    else if(!first_boot_fetch) {require(value==uint8_t(boot_prom::base),"PROM reset vector low");reset_lo=true;}
                }
                if(read && address==0xfffd) {
                    if(result.releases) {require(value==image[0xfffd],"downloaded vector high");vector_hi=true;}
                    else if(!first_boot_fetch) {require(value==(boot_prom::base>>8),"PROM reset vector high");reset_hi=true;}
                }
                if(fetch && address==boot_prom::base && !first_boot_fetch) {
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
                d.read(0x0200);
            }
            rtl_cpu_complete(&cpu);
            result.steps=step+1;
            if(result.entered || result.failed) break;
            if(stop==Stop::Partial && result.received.size()>=partial &&
               result.image_writes==partial-7) break;
            if(stop==Stop::Wait && result.received.size()==stream.size() &&
               step-last_progress>=2000) break;
        }
        d.observe_memory={};
    } catch(...) {d.observe_memory={};throw;}
    require(first_boot_fetch,"CPU never fetched PROM reset entry");
    require(result.requests==1,"CPU BOOT_DOWNLOAD request count="+std::to_string(result.requests));
    require(service.requests==1,"SPI BOOT_DOWNLOAD request count="+std::to_string(service.requests));
    require(result.steps<max_cycles,"boot exceeded CPU-cycle budget");
    const auto& bytes=d.memory.bytes();
    const std::string msg="1ST BOOT - WAIT";
    for(unsigned i=0;i<msg.size();++i)
        require(bytes[0x400+i]==uint8_t(msg[i]|0x80),"boot screen text mismatch");
    require(std::all_of(bytes.begin()+0x400+msg.size(),bytes.begin()+0x800,
                        [](uint8_t v){return v==0xa0;}),"boot did not clear text page 1");
    if(stop==Stop::Complete) {
        require(result.entered && !result.failed && result.releases==1,"boot did not enter downloaded ROM");
        require(result.received==stream && result.image_writes==57344,"incomplete production image");
        for(auto r:ranges) for(unsigned i=r.first;i<r.first+r.second;++i)
            require(bytes[rom_base+i]==image[i] && result.writes[i]==1,
                    "final ROM mismatch at "+std::to_string(i));
        for(unsigned i=0x3000;i<0x4000;++i)
            require(bytes[rom_base+i]==initial_byte(rom_base+i),"reserved slot 3 modified");
        require(d.reference.aux==0 && !d.reference.altzp && !d.reference.ramrd &&
                !d.reference.ramwr && !d.reference.lc_write && !d.reference.lc_read,
                "handoff mapping not restored");
        require(cpu.regs.e && cpu.regs.a.b==0 && cpu.regs.x.b==0 && cpu.regs.y.b==0 &&
                cpu.regs.sp.w==0x01fc && (cpu.regs.p.b&0xcf)==0x04,
                "handoff CPU reset register contract");
    } else {
        require(!result.entered && !result.releases && d.reference.boot,"failed/partial boot released overlay");
        if(stop==Stop::FailLoop) require(result.failed,"malformed response did not enter fail loop");
        else require(!result.failed,"valid partial stream entered fail loop");
        if(stop==Stop::Wait) require(result.received==stream,"truncated prefix not fully consumed");
        if(stop==Stop::Partial) {
            require(result.received.size()==partial,"partial stop count");
            require(result.image_writes==partial-7,"partial image write count");
        }
        require(d.read(boot_prom::base,true)==d.boot_rom.front(),"overlay lost on failure/partial boot");
    }
    d.verify_memory();
    std::cout<<"Boot: CPU cycles="<<result.steps<<" SPI frames="<<service.frames
             <<" RX="<<result.received.size()<<" image writes="<<result.image_writes
             <<" release="<<result.releases<<" entry="<<result.entered
             <<" fail_loop="<<result.failed<<"\n";
    return result;
}
void post_protection(Driver& d) {
    const auto& bytes=d.memory.bytes();
    std::vector<uint8_t> snapshot(bytes.begin()+rom_base,bytes.end());
    d.write(0xc073,15);d.write(0xc005);d.write(0xc009);
    d.write(0x1000,0x7b);
    d.read(0xc081);d.read(0xc081);d.write(0xd000,0x3a);
    d.read(0xc089);d.read(0xc089);d.write(0xd000,0x17);
    d.read(0xc082);
    require(std::equal(snapshot.begin(),snapshot.end(),bytes.begin()+rom_base),
            "post-handoff protection failed");
}
}
bool is_phase5(const std::string& name) {
    return name=="boot_download" || name=="boot_bad_envelope" ||
           name=="boot_bad_headers" || name=="boot_bad_end" ||
           name=="boot_truncated" || name=="boot_reset_retry";
}
void run_phase5(Driver& d,const std::string& name) {
    prepare_image();
    const auto good=response();
    if(name=="boot_download") {
        execute(d,good,Stop::Complete,256);
        post_protection(d);
    } else if(name=="boot_bad_envelope") {
        for(unsigned i=0;i<4;++i) {
            d.reset();auto fault=good;fault[i]^=1;fault.resize(i+1);
            auto r=execute(d,fault,Stop::FailLoop);
            require(r.received.size()==i+1 && r.image_writes==0,"invalid envelope accepted data");
        }
    } else if(name=="boot_bad_headers") {
        for(unsigned i=0;i<3;++i) {
            d.reset();auto fault=good;fault[4+i]^=1;fault.resize(5+i);
            auto r=execute(d,fault,Stop::FailLoop);
            require(r.received.size()==5+i && r.image_writes==0,"invalid first header accepted data");
        }
        // Corrupt the second record after a complete first record.
        d.reset();auto fault=good;const unsigned index=4+3+0x1000;
        fault[index]^=1;fault.resize(index+1);
        auto r=execute(d,fault,Stop::FailLoop);
        require(r.image_writes==0x1000,"later malformed record wrote unexpected data");
    } else if(name=="boot_bad_end") {
        auto fault=good;fault.back()=1;
        auto r=execute(d,fault,Stop::FailLoop);
        require(r.received==fault && r.image_writes==57344,"bad END rejected too early");
    } else if(name=="boot_truncated") {
        auto fault=good;fault.resize(4+3+256);
        auto r=execute(d,fault,Stop::Wait);
        require(r.image_writes==256,"truncated data prefix not exactly written");
    } else if(name=="boot_reset_retry") {
        constexpr unsigned partial_data=512;
        constexpr unsigned partial_response=4+3+partial_data;
        const auto interrupted=execute(d,good,Stop::Partial,
                                       /*delay=*/0,/*partial=*/partial_response);
        require(interrupted.image_writes==partial_data,"interrupted image write count");
        const auto* image=rom_backing_data();
        for(unsigned i=0;i<partial_data;++i)
            require(d.memory.bytes()[rom_base+0x1000+i]==image[0x1000+i],
                    "interrupted image prefix mismatch");
        // Reset the actual RTL and CPU; preserve physical backing memory.
        // The new full stream must overwrite every approved range.
        d.reset();
        execute(d,good,Stop::Complete,64);
        post_protection(d);
    } else throw std::runtime_error("unknown Phase 5 scenario");
}
