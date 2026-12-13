#include "Vapple_system_dma.h"
#include "verilated.h"
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
constexpr unsigned grant=1,busy=2,ready=4,error=8,target=16,fatal=128;
constexpr unsigned half=SYSTEM_CLOCK_HZ==100700000?48:24;
void check(bool ok,const char* msg) {if(!ok) throw std::runtime_error(msg);}
struct Test {
    Vapple_system_dma r;
    unsigned rises=0,falls=0;
    Test() {reset();}
    void tick(bool rise=false,bool fall=false) {
        r.cpu_rise_ce=rise;r.cpu_fall_ce=fall;
        r.clk=0;r.eval();
        rises+=r.dma_rise_ce;falls+=r.dma_fall_ce;
        r.clk=1;r.eval();r.clk=0;r.eval();
        r.cpu_rise_ce=0;r.cpu_fall_ce=0;r.eval();
    }
    void reset() {
        r.reset_n=0;
        r.dma_addr_l=0;r.dma_addr_h=0;r.dma_addr_bank=0;r.data_in=0;r.control=0;
        r.addr_l_wr=0;r.addr_h_wr=0;r.addr_bank_wr=0;r.control_wr=0;
        r.write_req=0;r.read_req=0;r.read_ack=0;
        r.cpu_halted=0;r.cpu_ready=1;r.boot_active=1;
        r.dma_done=0;r.dma_rdata_valid=0;r.dma_rdata=0;
        tick();tick();r.reset_n=1;tick();
        rises=falls=0;
        check(r.status==0&&!r.halt_request&&!r.bus_granted&&!r.dma_cycle,"reset contract");
    }
    // Drive the semantic register interface, not SPI selector numbers.
    void pulse(CData& strobe) {
        strobe=1;tick();strobe=0;r.eval();
    }
    void control(unsigned v) {r.control=uint8_t(v);pulse(r.control_wr);}
    void addr_l(unsigned v) {r.dma_addr_l=uint8_t(v);pulse(r.addr_l_wr);}
    void addr_h(unsigned v) {r.dma_addr_h=uint8_t(v);pulse(r.addr_h_wr);}
    void addr_bank(unsigned v) {r.dma_addr_bank=uint8_t(v);pulse(r.addr_bank_wr);}
    void write_req(unsigned v) {r.data_in=uint8_t(v);pulse(r.write_req);}
    void read_req() {pulse(r.read_req);}
    void read_ack() {pulse(r.read_ack);}
    void address(uint32_t a) {
        addr_l(a&255);addr_h((a>>8)&255);addr_bank((a>>16)&255);
        check(r.dma_addr==a,"address registers");
    }
    void halt(unsigned ctrl=1) {
        control(ctrl);check(r.halt_request&&!r.bus_granted,"halt request without grant");
        tick(true);tick(false,true);check(!r.bus_granted,"grant without CPU ack");
        r.cpu_halted=1;tick();check(!r.bus_granted,"grant outside fall");
        tick(false,true);check(r.bus_granted&&(r.status&grant),"grant after CPU ack and fall");
    }
    void arm() {
        check((r.status&busy)&&!r.dma_cycle,"queued command");
        tick(false,true);check(r.dma_cycle,"arm at fall");
        for(unsigned i=1;i<half;++i)tick();
    }
    void begin() {arm();tick(true);check(r.dma_cycle,"active cycle");}
    void finish(uint8_t value=0,bool on_fall=false) {
        for(unsigned i=1;i<half;++i) {
            r.dma_done=!on_fall&&i==2;
            r.dma_rdata_valid=r.dma_done&&r.dma_rw;r.dma_rdata=value;
            tick();
            check(r.status&busy,"released before fall");
        }
        r.dma_done=on_fall;r.dma_rdata_valid=on_fall&&r.dma_rw;r.dma_rdata=value;
        tick(false,true);r.dma_done=0;r.dma_rdata_valid=0;tick();
        check(!(r.status&busy)&&!r.dma_cycle,"transfer not retired");
    }
    void read(uint32_t a,uint8_t v,bool late=false) {
        address(a);read_req();begin();check(r.dma_rw&&!r.dma_m1,"read pins");
        finish(v,late);check((r.status&ready)&&r.data_out==v,"read result");
        read_ack();check(!(r.status&ready),"result not consumed");
    }
    void write(uint32_t a,uint8_t v) {
        address(a);write_req(v);begin();check(!r.dma_rw&&r.dma_wdata==v&&!r.dma_m1,"write pins");
        finish();
    }
};
void ownership(Test& t) {
    t.write_req(0x55);check(t.r.status&error,"ungranted write accepted");
    t.halt(9);check(!(t.r.status&error)&&t.r.dma_cpu_sel&&!t.r.dma_memory_sel,"CPU target");
    t.control(3);check(t.r.dma_memory_sel&&!t.r.dma_cpu_sel,"memory target");
    t.control(0);check(t.r.halt_request&&t.r.bus_granted,"premature resume");
    t.tick(false,true);check(!t.r.halt_request&&!t.r.bus_granted,"resume at fall");
    t.r.cpu_halted=0;t.tick();check(!(t.r.status&fatal),"normal resume fault");
    check(t.rises==0&&t.falls==0,"idle generated bus cycles");
}
void transfers(Test& t) {
    t.halt(1);
    for(unsigned v=0;v<256;++v) {
        t.write(0xc000+v,uint8_t(v));t.read(0xc000+v,uint8_t(v^0xff),v%2);
    }
    t.control(3);
    for(unsigned bank=0;bank<17;++bank) {
        t.write((bank<<16)|0x1234,uint8_t(bank));
        t.read((bank<<16)|0xfffe,uint8_t(0x70+bank));
    }
    check(t.rises==546&&t.falls==546,"not exactly one rise/fall per transaction");
}
void increment(Test& t) {
    t.halt(7);
    t.address(0xfffe);
    for(unsigned i=0;i<4;++i) {
        t.write_req(i);t.begin();t.finish();
        check(t.r.dma_addr==0xffff+i,"24-bit address increment");
    }
    t.address(0x10ffff);t.read_req();t.begin();t.finish(0x91);
    check(t.r.dma_addr==0x110000,"end of aperture increment");
    t.read_ack();t.read_req();check((t.r.status&error)&&!(t.r.status&busy),"out of range read");
    t.control(13);t.address(0xffff);t.write_req(0xab);t.begin();t.finish();
    check(t.r.dma_addr==0x10000,"CPU address overflow");
    t.write_req(0xcd);check((t.r.status&error)&&!(t.r.status&busy),"CPU address silently truncated");
}
void interlocks(Test& t) {
    t.halt(7);t.address(0x12345);t.read_req();
    t.r.cpu_ready=0;t.tick(false,true);t.tick(true);
    check(!t.r.dma_cycle&&t.rises==0,"started before memory ready");
    t.control(0);t.addr_bank(0xff);t.write_req(0xee);
    check((t.r.status&error)&&t.r.dma_addr==0x12345&&t.r.dma_memory_sel,"busy mutation");
    // The SPI staging registers may change while a request is pending;
    // without an accepted strobe they cannot affect the live address/data.
    t.r.control=0;t.r.dma_addr_l=0xee;t.r.dma_addr_h=0xff;
    t.r.dma_addr_bank=0xfe;t.r.data_in=0x99;t.tick();
    check(t.r.dma_addr==0x12345&&t.r.dma_memory_sel&&t.r.halt_request,
          "unstrobed transport staging changed live request");
    t.r.cpu_ready=1;t.begin();
    // Invalid completion must not complete a read.
    t.r.dma_done=1;t.r.dma_rdata_valid=0;t.tick();t.r.dma_done=0;
    t.finish(0xa7);
    check(t.r.dma_addr==0x12346&&t.r.data_out==0xa7&&(t.r.status&ready),"response capture");
    t.control(0);t.addr_l(0);t.read_req();
    check(t.r.halt_request&&t.r.dma_addr==0x12346&&t.r.data_out==0xa7&&
          (t.r.status&ready)&&!(t.r.status&busy),"unread result overwritten");
    t.read_ack();t.control(11);
    check(!(t.r.status&error)&&!(t.r.status&ready),"error clear/result consume");
    t.control(0);t.tick(false,true);check(!t.r.halt_request,"resume after result");
}
void protection(Test& t) {
    t.halt(3);t.r.boot_active=0;t.address(0x100000);t.write_req(0x11);
    check((t.r.status&error)&&!(t.r.status&busy)&&!t.r.dma_cycle,"protected ROM write accepted");
    t.read(0x10ffff,0xfe);
    t.control(11);t.write(0xfffff,0x22);
    t.r.boot_active=1;t.address(0x100000);t.write_req(0x33);
    t.r.boot_active=0;t.tick(false,true);
    check((t.r.status&error)&&!(t.r.status&busy)&&!t.r.dma_cycle,"protection not rechecked before arm");
    t.r.boot_active=1;t.write(0x100000,0x44);
    t.control(1);t.address(0x10000);t.read_req();
    check((t.r.status&error)&&!(t.r.status&busy),"mapped mode accepted bank byte");
}
void recovery(Test& t) {
    t.halt(1);t.address(0x400);t.write_req(0x41);t.begin();
    for(unsigned i=1;i<half;++i)t.tick();
    t.tick(false,true);
    check((t.r.status&(fatal|busy|error))==(fatal|busy|error)&&t.r.halt_request&&
          t.r.bus_granted&&!t.r.dma_cycle,"missing completion not fatal");
    t.control(8);t.write_req(0x42);t.tick(true);t.tick(false,true);
    check(t.r.halt_request&&t.rises==1,"fault retried or resumed");
    t.reset();t.halt(3);t.address(0x200);t.read_req();t.begin();t.reset();
    t.halt(3);t.read(0x200,0x89);
    t.r.cpu_halted=0;t.tick();
    check(t.r.status&fatal,"lost halt acknowledgement not fatal");
}
}
int main(int argc,char** argv) {
    Verilated::commandArgs(argc,argv);Verilated::threadContextp()->threads(1);
    const std::string name=argc==2?argv[1]:"";
    try {
        Test t;
        if(name=="ownership")ownership(t);
        else if(name=="transfers")transfers(t);
        else if(name=="increment")increment(t);
        else if(name=="interlocks")interlocks(t);
        else if(name=="protection")protection(t);
        else if(name=="recovery")recovery(t);
        else throw std::runtime_error("unknown DMA test");
        std::cout<<"PASS DMA "<<name<<" "<<SYSTEM_CLOCK_HZ<<" Hz\n";
        return 0;
    } catch(const std::exception& e) {
        std::cerr<<"FAIL DMA "<<name<<": "<<e.what()<<"\n";return 1;
    }
}
