// Exercise the assembled Slot Mouse ROM on our native 65816 model with the
// production IOMEM and mouse controller. Model Cn/C800 selection explicitly,
// so a missing IRQ mask or incorrect expansion handoff is a test failure.
#include "iomem.h"
#include "rtl_cpu_65816.h"
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"%s:%d: %s\n",__FILE__,__LINE__,#x); exit(1); } } while (0)
static uint8_t memory[65536], slot_rom[4096], req, resp;
static unsigned slot, selected_slot, requests, reads;
static bool request_pending, response_pending, irq;
static uint64_t now;
static iomem_t io;
static rtl_access_t cpu;

void timer_Start(timer_data_t *t,uint32_t p) { (void)t; (void)p; }
bool_t timer_Check(timer_data_t *t) { (void)t; return TRUE; }
uint64_t system_timer_get_us(void) { return 0; }
void tthread_sleep_usecs(int n) { (void)n; }

static bool frame(void *ctx,uint8_t sel,uint8_t data,spi_reply_t *reply)
{
    (void)ctx;
    reply->flags=(request_pending?SPI_FLAG_REQUEST:0)|(response_pending?SPI_FLAG_RESPONSE:0);
    reply->data=SPI_UNUSED_REPLY;
    if (sel==SPI_APL2CTRL && request_pending) {
        reply->data=req;
        request_pending=false;
    } else if (sel==SPI_CTRL2APL) {
        CHECK(!response_pending);
        resp=data; response_pending=true;
    } else if (sel==SPI_MOUSE_IRQ) {
        irq=data!=0;
    } else CHECK(sel==SPI_POLL || sel==SPI_APL2CTRL);
    return true;
}

static uint8_t read_bus(uint16_t addr)
{
    if (addr>=0xc100 && addr<=0xc7ff) {
        selected_slot=(addr>>8)&7;
        CHECK(selected_slot==slot);
        return slot_rom[addr&0xff];
    }
    if (addr==0xcfff) { selected_slot=0; return 0; }
    if (addr>=0xc800 && addr<0xcfff) {
        CHECK(selected_slot==slot && cpu.regs.p.f_i);
        return slot_rom[addr-0xc000];
    }
    switch (addr) {
    case 0xc0f1: CHECK(cpu.regs.p.f_i); return request_pending?0x80:0;
    case 0xc0f3: CHECK(cpu.regs.p.f_i); return response_pending?0x80:0;
    case 0xc0f2:
        CHECK(cpu.regs.p.f_i && response_pending);
        response_pending=false; ++reads;
        return resp;
    default:
        CHECK(addr<0xc080 || addr>=0xc100);
        return memory[addr];
    }
}

static void write_bus(uint16_t addr,uint8_t value)
{
    if (addr==0xcfff) { selected_slot=0; return; }
    if (addr==0xc0f1) {
        CHECK(cpu.regs.p.f_i && !request_pending);
        req=value; request_pending=true; ++requests;
    } else {
        CHECK(addr<0xc080 || addr>=0xc100);
        memory[addr]=value;
    }
}

// Invoke a table entry or the BASIC I/O entry with both incoming I states.
// The final PC, A, X, Y and stack are checked to catch damaged return frames.
static void call(uint8_t entry,uint8_t a,bool masked,bool expect_carry,bool check_regs)
{
    const uint8_t page=0xc0+slot;
    const uint8_t caller[]={0x20,entry,page,0xea}; // JSR Cnxx
    memcpy(memory+0x0800,caller,sizeof caller);
    selected_slot=7; // emulate another peripheral's last selected expansion
    rtl_init_65816(&cpu);
    cpu.cpu_real_time=FALSE; cpu.exec_state=Exec_State_Fetch;
    cpu.regs.e=TRUE; cpu.regs.p.f_m=cpu.regs.p.f_x=TRUE;
    cpu.regs.p.f_i=masked; cpu.regs.a.b=a; cpu.regs.x.b=page; cpu.regs.y.b=slot<<4;
    cpu.regs.sp.w=0x01ef; cpu.regs.pc=0x0800;
    for (unsigned i=0;i<30000;++i) {
        if (cpu.regs.pc==0x0803 && cpu.exec_state==Exec_State_Fetch) {
            CHECK(cpu.regs.sp.w==0x01ef && cpu.regs.p.f_i==masked);
            if (check_regs) {
                CHECK(cpu.regs.a.b==a && cpu.regs.x.b==page && cpu.regs.y.b==(slot<<4));
                CHECK(cpu.regs.p.f_c==expect_carry);
            }
            CHECK(!request_pending && !response_pending);
            return;
        }
        rtl_cpu_execute(&cpu);
        if (cpu.instr_state==Instr_State_BusWrite)
            write_bus((uint16_t)cpu.addr_req,(uint8_t)cpu.data_xfer);
        else if (cpu.instr_state==Instr_State_BusRead)
            cpu.data_xfer=read_bus((uint16_t)cpu.addr_req);
        rtl_cpu_complete(&cpu);
        ++now;
        if (!(i%5)) {
            iomem_event_t event=iomem_step(&io,now,frame,NULL);
            CHECK(event==IOMEM_NO_EVENT || event==IOMEM_IDLE_POLL);
        }
    }
    CHECK(!"Mouse ROM call did not return");
}

static void drain(void)
{
    for (unsigned i=0;i<10;++i) {
        iomem_event_t ev=iomem_step(&io,++now,frame,NULL);
        CHECK(ev==IOMEM_NO_EVENT || ev==IOMEM_IDLE_POLL);
    }
}

static void run(unsigned n,bool masked)
{
    slot=n;
    iomem_init(&io,(rom_image_t){0});
    request_pending=response_pending=irq=false;
    const unsigned x=0xc0+slot;
    const unsigned sx=0x3b8+x, sy=0x438+x, xh=0x4b8+x, yh=0x538+x;
    const unsigned status=0x6b8+x, mode=0x738+x;
    call(slot_rom[0x19],0,masked,false,false); // InitMouse
    CHECK(!memory[sx] && !memory[sy] && !memory[status] && !memory[mode]);
    call(slot_rom[0x12],7,masked,false,true); // SetMouse
    CHECK(memory[mode]==7);
    // Clamp X to $0100-$0200 (global unslotted clamp parameter holes).
    memory[0x478]=0; memory[0x4f8]=0;
    memory[0x578]=1; memory[0x5f8]=2;
    call(slot_rom[0x17],0,masked,false,true);
    memory[sx]=0xff; memory[xh]=0; memory[sy]=0x80; memory[yh]=0;
    call(slot_rom[0x16],0,masked,false,false);
    CHECK(memory[sx]==0 && memory[xh]==1 && memory[sy]==0x80);
    mouse_card_input(&io.mouse,1,32,-10); drain();
    CHECK(irq);
    // Multiscribe installs IRQ vectors in language-card RAM. The
    // monitor ROM at FF58 is not necessarily visible to an IRQ handler.
    // A distinct non-RTS opcode makes accidental dependence deterministic.
    const uint8_t monitor_rts=memory[0xff58];
    const uint8_t scratch=memory[0x45]=0xa7;
    memory[0xff58]=0xdb; // STP, deliberately not RTS.
    call(slot_rom[0x13],0x42,masked,false,true);
    CHECK(memory[status]==6 && !irq && memory[0x45]==scratch);
    call(slot_rom[0x13],0x42,masked,true,true); // no pending IRQ
    CHECK(memory[status]==0 && memory[0x45]==scratch);
    memory[0xff58]=monitor_rts;
    call(slot_rom[0x14],0,masked,false,false);
    CHECK(memory[sx]==32 && memory[xh]==1 && memory[sy]==118 && memory[yh]==0);
    CHECK(memory[status]==(MOUSE_MOVED|MOUSE_BUTTON));
    call(slot_rom[0x13],0x42,masked,true,true); // no pending IRQ
    CHECK(memory[status]==0);
    call(slot_rom[0x18],0,masked,false,false);
    call(slot_rom[0x14],0,masked,false,false);
    CHECK(memory[sx]==0 && memory[xh]==1 && memory[sy]==0);
    call(slot_rom[0x15],0,masked,false,false);
    call(slot_rom[0x14],0,masked,false,false);
    CHECK(memory[sx]==0 && memory[xh]==1 && memory[sy]==0);
    call(slot_rom[0x12],16,masked,true,false); // invalid mode: no mailbox access
    CHECK(cpu.regs.p.f_c);
    // BASIC output via Cn00 and subsequent input via Cn05. Original
    // reference's COUT stack imbalance would not return to $0803.
    memory[0x38]=1; memory[0x39]=0; // not initial IN# hook
    call(0,1,masked,false,false);
    CHECK(io.mouse.mode==MOUSE_ON && cpu.regs.a.b==1);
    call(5,0,masked,false,false);
    CHECK(cpu.regs.a.b==('2'|0x80)); // X=256 (clamp)
}

int main(int argc,char **argv)
{
    CHECK(argc==3);
    FILE *f=fopen(argv[1],"rb");
    CHECK(f);
    const size_t n=fread(slot_rom,1,sizeof slot_rom,f);
    CHECK(n>0x800 && n<sizeof slot_rom && fgetc(f)==EOF);
    fclose(f);
    f=fopen(argv[2],"rb");
    CHECK(f && fread(memory+0x8000,1,0x8000,f)==0x8000); fclose(f);
    CHECK(memory[0xff58]==0x60);
    CHECK(slot_rom[5]==0x38 && slot_rom[6]==0x90 && slot_rom[8]==0xb8 && slot_rom[0x0b]==1 &&
          slot_rom[0x0c]==0x20 && slot_rom[0xfb]==0xd6 && slot_rom[0xff]==1);
    run(5,false); run(5,true); run(1,false); run(6,true);
    puts("Mouse ROM: all public calls and BASIC I/O, relocatable slots 1/5/6, caller IRQ state restored");
    return 0;
}
