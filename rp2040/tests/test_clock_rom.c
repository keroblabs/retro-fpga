// Run the assembled production ROM on the project's native 65816 model.
// Only the bus-visible mailbox is modeled here; actual IOMEM C service
// prepares and transmits every byte. RTL and SPI timing have separate tests.
#include "iomem.h"
#include "rtl_cpu_65816.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"%d: %s\n",__LINE__,#x); exit(1); } } while (0)
static uint8_t memory[65536], slot_rom[256], request_byte, response_byte;
static bool request_pending, response_pending, synchronized;
static unsigned requests, reads;
static iomem_t io;
static rtl_access_t cpu;

// CPU runs untimed in this test. No simulated clock/RTC data in these hooks.
void timer_Start(timer_data_t *t,uint32_t p) { (void)t; (void)p; }
bool_t timer_Check(timer_data_t *t) { (void)t; return TRUE; }
uint64_t system_timer_get_us(void) { return 0; }
void tthread_sleep_usecs(int n) { (void)n; }
static bool time_source(uint64_t now,uint64_t *utc)
{
    (void)now;
    *utc=UINT64_C(1797710109000000);
    return synchronized;
}
static bool frame(void *ctx,uint8_t selector,uint8_t data,spi_reply_t *reply)
{
    (void)ctx;
    reply->flags=(request_pending?SPI_FLAG_REQUEST:0)|(response_pending?SPI_FLAG_RESPONSE:0);
    reply->data=SPI_UNUSED_REPLY;
    if (selector==SPI_APL2CTRL && request_pending) {
        reply->data=request_byte; request_pending=false;
    } else if (selector==SPI_CTRL2APL) {
        CHECK(!response_pending);
        response_byte=data; response_pending=true;
    } else CHECK(selector==SPI_POLL);
    return true;
}
static uint8_t read_bus(uint16_t address)
{
    switch (address) {
    case 0xc0f1: CHECK(cpu.regs.p.f_i); return request_pending?0x80:0;
    case 0xc0f3: CHECK(cpu.regs.p.f_i); return response_pending?0x80:0;
    case 0xc0f2:
        CHECK(cpu.regs.p.f_i && response_pending);
        response_pending=false; reads++;
        return response_byte;
    default:
        // Slot-relative I/O would indicate the original emulator's address
        // detection was incorrectly used for the fixed Slot 7 IOMEM.
        CHECK(address<0xc080 || address>=0xc100);
        return memory[address];
    }
}
static void write_bus(uint16_t address,uint8_t value)
{
    if (address==0xc0f1) {
        CHECK(cpu.regs.p.f_i && !request_pending && value==IOMEM_GET_CLOCK);
        request_byte=value; request_pending=true; requests++;
    } else {
        CHECK(address<0xc080 || address>=0xc100);
        memory[address]=value;
    }
}
static void execute(unsigned slot,bool valid,bool masked)
{
    const uint16_t addr=(uint16_t)(0xc000+256u*slot);
    memcpy(memory+addr,slot_rom,256);
    // Caller matches ProDOS's A3/WRITE then READ convention; stop at
    // the first post-call instruction, with original stack restored.
    uint8_t caller[]={0xa9,0xa3,0x20,0x0b,(uint8_t)(addr>>8),
                     0x20,0x08,(uint8_t)(addr>>8),0xea};
    memcpy(memory+0x0800,caller,sizeof caller);
    memset(memory+0x01ff,0x99,20);
    memory[0x40]=0x5a; memory[0x41]=0xa5;
    requests=reads=0; request_pending=response_pending=false; synchronized=valid;
    iomem_init(&io,(rom_image_t){0});
    iomem_set_clock_source(&io,time_source);
    rtl_init_65816(&cpu);
    cpu.cpu_real_time=FALSE; cpu.exec_state=Exec_State_Fetch;
    cpu.regs.e=TRUE; cpu.regs.p.f_m=cpu.regs.p.f_x=TRUE; cpu.regs.p.f_i=masked;
    cpu.regs.sp.w=0x01ef; cpu.regs.pc=0x0800;
    for (unsigned i=0;i<20000;i++) {
        if (cpu.regs.pc==0x0808 && cpu.exec_state==Exec_State_Fetch) {
            CHECK(cpu.regs.sp.w==0x01ef && cpu.regs.x.b==(slot<<4) && cpu.regs.p.f_i==masked);
            CHECK(memory[0x2b]==(slot<<4) && memory[0x40]==0x5a && memory[0x41]==0xa5);
            CHECK(memory[0x0212]==0x99 && requests==1 && !response_pending && !request_pending);
            CHECK(reads==(valid?19:2));
            const char expected[]="12,06,19,19,55,09";
            for (unsigned k=0;k<CLOCK_TEXT_LENGTH;k++)
                CHECK(memory[0x200+k]==(valid?((uint8_t)expected[k]|0x80u):0));
            CHECK(memory[0x211]==0);
            return;
        }
        rtl_cpu_execute(&cpu);
        if (cpu.instr_state==Instr_State_BusWrite)
            write_bus((uint16_t)cpu.addr_req,(uint8_t)cpu.data_xfer);
        else if (cpu.instr_state==Instr_State_BusRead)
            cpu.data_xfer=read_bus((uint16_t)cpu.addr_req);
        rtl_cpu_complete(&cpu);
        // Give the mailbox service only periodic opportunities to run.
        if (!(i%4)) {
            iomem_event_t event=iomem_step(&io,i,frame,NULL);
            CHECK(event==IOMEM_NO_EVENT || event==IOMEM_IDLE_POLL);
        }
    }
    CHECK(!"Clock ROM did not return");
}
int main(int argc,char **argv)
{
    CHECK(argc==3);
    FILE *f=fopen(argv[1],"rb");
    CHECK(f && fread(slot_rom,1,256,f)==256 && fgetc(f)==EOF); fclose(f);
    f=fopen(argv[2],"rb");
    CHECK(f && fread(memory+0x8000,1,0x8000,f)==0x8000); fclose(f);
    CHECK(memory[0xff58]==0x60);
    CHECK(slot_rom[0]==0x08 && slot_rom[2]==0x28 && slot_rom[4]==0x58 && slot_rom[6]==0x70);
    execute(4,true,false); execute(4,true,true); execute(5,true,false); execute(5,false,true); execute(1,true,false);
    puts("Assembled Clock Card ROM executes at slots 1/4/5, valid and unavailable time");
    return 0;
}
