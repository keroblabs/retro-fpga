#include "cpu_bus.h"
#include <fstream>
#include <iostream>
#include <sstream>
#include <iomanip>
#include <stdexcept>

namespace {
std::string hex(unsigned v) {
    std::ostringstream s; s<<std::hex<<std::uppercase<<v; return s.str();
}
void check(bool ok,const std::string& msg) {
    if (!ok) throw std::runtime_error(msg);
}
}
Driver::Driver(bool full_timing, bool verify_iou)
    :expected_memory(backing_size),half(full_timing ?
          (SYSTEM_CLOCK_HZ==100700000 ? 48 : 24) : 4),check_iou(verify_iou) {
    for (uint32_t i=0;i<backing_size;++i) expected_memory[i]=initial_byte(i);
    std::ifstream f(SYSTEM_BOOT_ROM);
    unsigned b;
    for(auto& v:boot_rom) {
        check(bool(f>>std::hex>>b) && b<=255,"invalid boot ROM file");
        v=uint8_t(b);
    }
    check(!(f>>b),"extra bytes in boot ROM");
    reset();
}
void Driver::tick() {
    if(before_tick) before_tick();
    rtl.clk=0; rtl.eval();
    rtl.clk=1; rtl.eval();
    rtl.clk=0; rtl.eval();
    ++cycles;
}
void Driver::reset(bool ready) {
    rtl.reset_n=0; rtl.cpu_ready=0;
    rtl.cpu_rise_ce=0; rtl.cpu_fall_ce=0;
    rtl.core_addr=0; rtl.core_rw=1; rtl.core_m1=0; rtl.core_wdata=0;
    rtl.core_halted=0; rtl.core_valid=1; rtl.debug_cpu_state=0x100;
    rtl.cpu_rdata=0; rtl.cpu_rdata_valid=0; rtl.cpu_done=0;
    rtl.v_blanking=0; rtl.spi_cs=1; rtl.spi_clk=0; rtl.spi_mosi=0; rtl.CAS_IN=0;
    rtl.sd_card_detect_n=1; rtl.sd_spi_miso=1;
    for(int i=0;i<8;++i) tick();
    check(!rtl.core_done && !rtl.core_rdata_valid && rtl.cpu_sdram_n,
          "reset left a live transaction");
    rtl.reset_n=1;
    for(int i=0;i<8;++i) tick();
    rtl.cpu_ready=ready;
    rtl.eval();
    reference=MmuReference{};
    iou=IouReference{};
    if(check_iou) verify_io_outputs();
}
void Driver::verify_io_outputs() const {
    const std::array<bool,14> pins{
        bool(rtl.SW_TEXT),bool(rtl.SW_MIXED),bool(rtl.SW_PAGE2),
        bool(rtl.SW_HIRES),bool(rtl.SW_ALTCHAR),bool(rtl.SW_80COL),
        bool(rtl.dhires_enable),bool(rtl.color_enable),
        bool(rtl.AN0),bool(rtl.AN1),bool(rtl.AN2),bool(rtl.AN3),
        bool(rtl.CAS_OUT),bool(rtl.SPK_OUT)
    };
    static const char* names[]={"TEXT","MIXED","video PAGE2","HIRES","ALTCHAR",
        "80COL","dhires_enable","color_enable","AN0","AN1","AN2","AN3","CAS_OUT","SPK_OUT"};
    const auto expected=iou.outputs(reference);
    for(unsigned i=0;i<pins.size();++i)
        if(pins[i]!=bool(expected & (1u<<i))) {
            std::ostringstream s;
            s<<"IOU output "<<names[i]<<" mismatch CPU $"<<std::hex<<unsigned(rtl.core_addr)
             <<" expected="<<bool(expected & (1u<<i))<<" actual="<<pins[i]
             <<std::dec<<" transaction "<<transactions<<" master edge "<<cycles;
            throw std::runtime_error(s.str());
        }
}
uint8_t Driver::access(Request r,unsigned delay,bool premature) {
    const Mapping wanted=reference.predict(r,boot_rom);
    rtl.core_addr=r.address; rtl.core_rw=r.read; rtl.core_m1=r.instruction;
    rtl.core_wdata=r.data;
    rtl.cpu_rise_ce=0; rtl.cpu_fall_ce=0;
    rtl.cpu_done=0; rtl.cpu_rdata_valid=0;
    rtl.eval();
    auto fail=[&](const char* why) {
        std::ostringstream s;
        s<<why<<" at CPU $"<<std::hex<<r.address<<" "
         <<(r.read?"read":"write")<<" AUX="<<reference.aux
         <<" boot="<<reference.boot<<" switches="
         <<reference.ramrd<<reference.ramwr<<reference.altzp
         <<reference.store80<<reference.hires<<reference.page2
         <<" expected backing $"<<wanted.address
         <<" got $"<<unsigned(rtl.cpu_addr)
         <<" select_n="<<unsigned(rtl.cpu_sdram_n)
         <<std::dec<<" transaction "<<transactions;
        throw std::runtime_error(s.str());
    };
    const bool selected=!rtl.cpu_sdram_n;
    if(selected!=(wanted.owner==Owner::Memory)) fail("memory ownership");
    if(selected && rtl.cpu_addr!=wanted.address) fail("translated address");
    if(rtl.cpu_addr>=0x200000u || rtl.cpu_rw!=r.read ||
       rtl.cpu_m1!=r.instruction || rtl.cpu_wdata!=r.data) fail("bus forwarding");
    // Capture the REAL bus. The reference never controls memory selection,
    // addresses or write values. It only provides expected assertions.
    const MemoryRequest actual{rtl.cpu_addr,bool(rtl.cpu_rw),rtl.cpu_wdata};
    if(!delay) delay=1;
    if(delay>=half) fail("test response beyond high phase");
    std::optional<uint8_t> expected=wanted.local_data;
    if(check_iou && wanted.owner==Owner::Local) {
        const auto value=iou.read_value(r,rtl.v_blanking,rtl.CAS_IN);
        if(value) expected=value;
    }
    if(wanted.owner==Owner::Memory) {
        if(r.read) {expected=expected_memory.at(wanted.address); ++memory_reads;}
        else {expected_memory.at(wanted.address)=r.data; ++memory_writes;}
    } else if(wanted.owner==Owner::Boot) ++boot_reads;
    else ++local_cycles;
    unsigned completions=0;
    uint8_t result=0;
    for(unsigned i=0;i<half;++i) {
        rtl.cpu_rise_ce=i==0;
        // Model an unselected bridge completion too: it must not win the
        // local/boot mux. In the selected case, use captured real pins.
        rtl.cpu_done=0; rtl.cpu_rdata_valid=0;
        if(i==delay && selected) {
            rtl.cpu_rdata=memory.respond(actual);
            if(observe_memory) observe_memory(actual);
            rtl.cpu_done=1; rtl.cpu_rdata_valid=actual.read;
        } else if(i==1 && !selected) {
            rtl.cpu_done=1; rtl.cpu_rdata_valid=1; rtl.cpu_rdata=0xe7;
        } else if(premature && selected && r.read && i==1 && delay>1) {
            rtl.cpu_done=1; rtl.cpu_rdata_valid=0; rtl.cpu_rdata=0x9d;
        }
        tick();
        if(check_iou) verify_io_outputs();
        if (rtl.SW_PAGE2!=(reference.page2 && !reference.store80) ||
            rtl.SW_HIRES!=reference.hires) fail("video state changed before fall");
        const unsigned due=wanted.owner==Owner::Local ? 0 :
                           wanted.owner==Owner::Boot ? 1 : delay;
        if(bool(rtl.core_done)!=(i==due)) fail("completion timing");
        if(bool(rtl.core_rdata_valid)!=(r.read && i>=due)) fail("read-valid timing");
        if(rtl.core_done) {
            ++completions; result=rtl.core_rdata;
            // MMU/IOU status reference models D7; the keyboard tests
            // separately verify the low seven bits of C011-C01F.
            const unsigned mask=(r.address>=0xc011 && r.address<=0xc01f)?0x80:0xff;
            if(r.read && expected && (result&mask)!=(*expected&mask)) {
                std::cerr<<"Expected data $"<<hex(*expected)<<" actual $"<<hex(result)<<"\n";
                fail("read data");
            }
        }
        if(r.read && i>=due && rtl.core_rdata!=result) fail("read data retention");
    }
    if(completions!=1) fail("completion count");
    rtl.cpu_rise_ce=0; rtl.cpu_done=0; rtl.cpu_rdata_valid=0;
    rtl.cpu_fall_ce=1; tick(); rtl.cpu_fall_ce=0;
    if (rtl.core_done || bool(rtl.core_rdata_valid)!=r.read ||
        (r.read && rtl.core_rdata!=result)) fail("completion or data at fall");
    reference.commit(r);
    if(check_iou) { iou.commit(r); verify_io_outputs(); }
    if(rtl.SW_PAGE2!=(reference.page2 && !reference.store80) ||
       rtl.SW_HIRES!=reference.hires) fail("video page/hires state");
    for(unsigned i=1;i<half;++i) {
        tick();
        if(check_iou) verify_io_outputs();
        if(rtl.core_done || bool(rtl.core_rdata_valid)!=r.read ||
           (r.read && rtl.core_rdata!=result)) fail("completion or data during low phase");
    }
    ++transactions;
    return result;
}
void Driver::verify_memory() const {
    const auto& actual=memory.bytes();
    for(uint32_t i=0;i<backing_size;++i)
        if(actual[i]!=expected_memory[i])
            throw std::runtime_error("backing memory mismatch at $"+hex(i));
}
void Driver::report(const std::string& name) const {
    std::cout<<"PASS "<<name<<" "<<SYSTEM_CLOCK_HZ<<" Hz"
             <<" transactions="<<transactions<<" master_edges="<<cycles
             <<" reads="<<memory_reads<<" writes="<<memory_writes
             <<" local="<<local_cycles<<" boot="<<boot_reads
             <<" phase="<<(half==4?"compressed":"full")<<"\n";
}
