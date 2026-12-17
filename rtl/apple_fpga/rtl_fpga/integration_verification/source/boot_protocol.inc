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
void prepare_image(const char* slot_image=INTEGRATION_SLOT7_BIN) {
    // Fixed Apple ROM plus the selected XA-built slot 7 image. No bytes
    // go into the simulated backing memory here.
    auto* slot=rom_backing_slot_buffer(7);
    require(slot!=nullptr,"slot 7 buffer");
    std::ifstream f(slot_image,std::ios::binary);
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

