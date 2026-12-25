// Direct, pin-only regression of the production P65C816/mcode RTL.
// Run without boot download, SDRAM, Apple MMU or Mouse Card.
#include "VP65C816.h"
#include "verilated.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
constexpr unsigned entry=0x8000, handler=0x9000;
enum class Cause { Php, Brk, Cop, Irq, IrqReleased, Nmi };
const char* name(Cause cause) {
    switch(cause) {
    case Cause::Php: return "PHP";
    case Cause::Brk: return "BRK";
    case Cause::Cop: return "COP";
    case Cause::Irq: return "IRQ";
    case Cause::IrqReleased: return "IRQ(released during entry)";
    case Cause::Nmi: return "NMI";
    }
    return "?";
}
bool hardware(Cause cause) {
    return cause==Cause::Irq||cause==Cause::IrqReleased||cause==Cause::Nmi;
}
unsigned vector_for(Cause cause,bool emulation) {
    if(cause==Cause::Nmi) return emulation?0xfffa:0xffea;
    if(cause==Cause::Cop) return emulation?0xfff4:0xffe4;
    if(cause==Cause::Brk) return emulation?0xfffe:0xffe6;
    return emulation?0xfffe:0xffee;
}
struct Bus {
    unsigned address, data;
    bool read, valid, opcode, vector;
};
struct Cpu {
    VP65C816 p;
    std::array<uint8_t,65536> ram{};
    std::vector<std::pair<unsigned,unsigned>> writes;
    std::vector<unsigned> vectors;
    unsigned cycles=0, last_opcode=0;
    bool armed=false;

    Cpu() {
        ram.fill(0xea); // NOP: no accidental BRK from uninitialized program space.
        p.CLK=0; p.RST_N=0; p.CE=1; p.RDY_IN=1;
        p.NMI_N=1; p.IRQ_N=1; p.ABORT_N=1; p.D_IN=0xea;
        p.eval();
    }
    ~Cpu() {p.final();}
    void check(bool condition,const std::string& what) const {
        if(!condition) {
            std::cerr<<"cycle "<<cycles<<" address=$"<<std::hex<<unsigned(p.A_OUT)
                     <<" last opcode=$"<<last_opcode<<std::dec<<"\nStack writes:";
            for(auto [address,data]:writes)
                std::cerr<<" $"<<std::hex<<address<<"=$"<<data;
            std::cerr<<"\nVector pulls:";
            for(auto address:vectors) std::cerr<<" $"<<address;
            std::cerr<<std::dec<<"\n";
            throw std::runtime_error(what);
        }
    }
    void install_vector(unsigned vector,unsigned target) {
        ram.at(vector)=uint8_t(target);
        ram.at(vector+1)=uint8_t(target>>8);
    }
    Bus tick() {
        p.eval();
        check(p.A_OUT<ram.size(),"unexpected nonzero bank");
        p.D_IN=ram[p.A_OUT];
        p.eval();
        const Bus b{unsigned(p.A_OUT),unsigned(p.WE_N?p.D_IN:p.D_OUT),
                    bool(p.WE_N),bool(p.VPA||p.VDA),
                    bool(p.VPA&&p.VDA&&p.WE_N),!p.VPB};
        if(p.RST_N) {
            check(p.RDY_OUT,"CPU did not advance");
            if(b.opcode) last_opcode=b.address;
            if(b.valid&&!b.read) {
                ram.at(b.address)=uint8_t(b.data);
                if(armed) writes.emplace_back(b.address,b.data);
            }
            if(armed&&b.valid&&b.read&&b.vector) vectors.push_back(b.address);
        }
        p.CLK=1; p.eval(); p.CLK=0; p.eval(); ++cycles;
        return b;
    }
    void reset() {
        for(unsigned i=0;i<3;++i) tick();
        p.RST_N=1;
    }
    void fetch(unsigned address) {
        for(unsigned i=0;i<200;++i) {
            auto b=tick();
            if(b.opcode&&b.address==address) return;
        }
        check(false,"opcode fetch timeout");
    }
    void stack_byte(unsigned index,unsigned value) const {
        check(index<writes.size(),"missing stack write");
        check(writes[index]==std::make_pair(0x1ffu-index,value),"wrong stack address/status/PC byte");
    }
};

void exercise(Cause cause,bool emulation,unsigned mx) {
    Cpu cpu;
    cpu.install_vector(0xfffc,entry);
    const auto vector=vector_for(cause,emulation);
    cpu.install_vector(vector,handler);
    cpu.ram[handler]=0x40; // RTI
    unsigned pos=entry;
    auto emit=[&](std::initializer_list<uint8_t> bytes) {
        for(auto byte:bytes) cpu.ram.at(pos++)=byte;
    };
    emit({0x78,0xa2,0xff,0x9a}); // SEI; LDX #$FF; TXS (SP=$01FF).
    if(!emulation) {
        emit({0x18,0xfb,0xc2,0x30}); // CLC; XCE; REP #$30
        if(mx) emit({0xe2,uint8_t(mx)}); // SEP selects actual native M/X.
    }
    // Clear N,V,D,I,Z,C without altering M/X. Set D,C to verify that
    // the interrupt saves the old status (I=0, D=1), before changing it.
    emit({0xc2,0xcf,0x38,0xf8}); // REP #$CF; SEC; SED
    const unsigned trigger=pos;
    if(cause==Cause::Brk) emit({0x00,0xea});
    if(cause==Cause::Cop) emit({0x02,0xea});
    const unsigned resume_min=pos;
    for(unsigned n=0;n<16;++n) emit({0xea});
    const unsigned php=pos;
    emit({0x08,0x28,0xea}); // PHP; PLP; NOP (also after RTI).

    const unsigned status=emulation?0x39:mx|0x09;
    const unsigned irq_status=emulation&&hardware(cause)?status&~0x10u:status;
    cpu.reset();
    if(cause==Cause::Php) {
        cpu.fetch(php);
        cpu.armed=true;
        cpu.fetch(php+2);
        cpu.check(cpu.vectors.empty()&&cpu.writes.size()==1,
                  "PHP/PLP unexpectedly entered an interrupt");
        cpu.stack_byte(0,status);
        return;
    }

    cpu.fetch(trigger);
    cpu.armed=true;
    if(cause==Cause::Irq||cause==Cause::IrqReleased) cpu.p.IRQ_N=0;
    if(cause==Cause::Nmi) cpu.p.NMI_N=0;

    // Run to handler using only normal CPU pins. For the early-release
    // case drop IRQ after the first actual stack write, before P is pushed.
    bool arrived=false;
    for(unsigned n=0;n<200;++n) {
        auto b=cpu.tick();
        if(cause==Cause::IrqReleased&&!cpu.writes.empty()) cpu.p.IRQ_N=1;
        if(b.opcode&&b.address==handler) {arrived=true;break;}
    }
    cpu.check(arrived,"interrupt handler not reached");
    cpu.p.IRQ_N=1; cpu.p.NMI_N=1;
    cpu.check(cpu.vectors==std::vector<unsigned>{vector,vector+1},"wrong vector pulls");
    const unsigned count=emulation?3:4;
    cpu.check(cpu.writes.size()==count,"wrong interrupt frame size");
    unsigned offset=0;
    if(!emulation) cpu.stack_byte(offset++,0); // saved PBR
    const unsigned resume=(cpu.writes[offset].second<<8)|cpu.writes[offset+1].second;
    if(hardware(cause))
        cpu.check(resume>=resume_min&&resume<php,"hardware IRQ/NMI saved PC outside NOP sled");
    else
        cpu.check(resume==trigger+2,"BRK/COP must skip the signature byte");
    cpu.stack_byte(offset++,resume>>8);
    cpu.stack_byte(offset++,resume&0xff);
    cpu.stack_byte(offset,irq_status);

    // First post-RTI opcode must be exactly the saved PC, not a
    // neighboring instruction. Subsequent PHP proves SP and P restored.
    bool returned=false;
    for(unsigned n=0;n<200;++n) {
        auto b=cpu.tick();
        if(b.opcode) {
            cpu.check(b.address==resume,"RTI returned to the wrong PC");
            returned=true;
            break;
        }
    }
    cpu.check(returned,"RTI did not return");
    cpu.fetch(php+2);
    cpu.check(cpu.writes.size()==count+1,"unexpected stack writes after RTI");
    cpu.check(cpu.writes.back()==std::make_pair(0x1ffu,status),"RTI did not restore SP/P");
    cpu.check(cpu.vectors.size()==2,"unexpected second interrupt");
}
// Reproduce the physical trace's stack depth and the ROM's B-bit
// discrimination sequence. No MMU model: this isolates CPU operations.
void exercise_dispatch() {
    Cpu cpu;
    cpu.install_vector(0xfffc,entry);
    cpu.install_vector(0xfffe,handler);
    const std::vector<uint8_t> setup{
        0x78,0xa2,0xfb,0x9a, // SEI; LDX #$FB; TXS
        0xa9,0x80,0x38,0x58  // LDA #$80; SEC; CLI (saved P=$A1)
    };
    std::copy(setup.begin(),setup.end(),cpu.ram.begin()+entry);
    const std::vector<uint8_t> dispatch{
        0xd8,0x48,0x48,0x48, // CLD; three PHA
        0x8a,0xba,0xe8,0xe8,0xe8,0xe8, // TXA; TSX; INX x4
        0x48,0x98,0x48, // PHA; TYA; PHA
        0xbd,0x00,0x01, // LDA $0100,X (saved P at $01F9)
        0x29,0x10,0xa8,0x88, // AND #$10; TAY; DEY
        0x30,0x03, // BMI IRQ path
        0x4c,0x00,0x92, // wrong: BRK
        0x4c,0x00,0x91  // correct: IRQ
    };
    std::copy(dispatch.begin(),dispatch.end(),cpu.ram.begin()+handler);
    cpu.reset();
    cpu.fetch(entry+setup.size()+1);
    cpu.armed=true;
    cpu.p.IRQ_N=0;
    bool status_read=false;
    for(unsigned n=0;n<200;++n) {
        const auto b=cpu.tick();
        if(b.opcode&&b.address==handler) {
            cpu.p.IRQ_N=1;
            cpu.check(cpu.ram[0x1f9]==0xa1,"unexpected physical-trace status");
        }
        if(cpu.last_opcode==handler+13 && b.valid && b.read && b.address==0x1f9) {
            cpu.check(b.data==0xa1,"dispatcher read wrong status");
            status_read=true;
        }
        if(b.opcode&&b.address==0x9200) cpu.check(false,"hardware IRQ misclassified as BRK");
        if(b.opcode&&b.address==0x9100) {
            cpu.check(status_read,"dispatcher did not read saved status at $01F9");
            return;
        }
    }
    cpu.check(false,"dispatcher timeout");
}
} // namespace

int main(int argc,char** argv) {
    Verilated::commandArgs(argc,argv);
    Verilated::threadContextp()->threads(1);
    unsigned passed=0,failed=0;
    for(unsigned mode=0;mode<5;++mode) {
        const bool emulation=mode==0;
        const unsigned mx=emulation?0x30:(mode-1)*0x10;
        for(auto cause:{Cause::Php,Cause::Brk,Cause::Cop,Cause::Irq,Cause::IrqReleased,Cause::Nmi}) {
            const std::string description=std::string(name(cause))+
                (emulation?" emulation":" native M/X="+std::to_string(mx>>4));
            try {
                exercise(cause,emulation,mx);
                std::cout<<"PASS "<<description<<"\n";
                ++passed;
            } catch(const std::exception& e) {
                std::cerr<<"FAIL "<<description<<": "<<e.what()<<"\n";
                ++failed;
            }
        }
    }
    try {
        exercise_dispatch();
        std::cout<<"PASS ROM-style IRQ discrimination at SP=$01FB\n";
        ++passed;
    } catch(const std::exception& e) {
        std::cerr<<"FAIL ROM-style IRQ discrimination: "<<e.what()<<"\n";
        ++failed;
    }
    std::cout<<passed<<" passed, "<<failed<<" failed\n";
    return failed?1:0;
}
