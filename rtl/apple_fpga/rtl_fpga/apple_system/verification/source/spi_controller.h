#pragma once
#include <cstdint>
#include <vector>
#include <cstddef>
class Driver;

struct SpiReply {
    unsigned status=0; // five sampled status bits, KBD/RX/TX in bits 2:0
    uint8_t data=0;
    unsigned samples=0;
};

// A wire-level controller: no direct register access or DUT internals.
// The clock schedule may run while Driver executes normal CPU bus cycles.
class SpiController {
public:
    explicit SpiController(Driver& driver);
    ~SpiController();
    SpiController(const SpiController&)=delete;
    SpiController& operator=(const SpiController&)=delete;
    void start(unsigned selector,uint8_t payload,unsigned half=6,
               unsigned edges=14,unsigned offset=0,bool preamble=true,
               bool jitter=false);
    SpiReply finish();
    SpiReply exchange(unsigned selector,uint8_t payload=0,unsigned half=6,
                      unsigned edges=14,bool jitter=false);
    const SpiReply& completed_reply() const {return reply;}
    bool busy() const {return pos<schedule.size();}
    size_t elapsed() const {return pos;}
    size_t preamble_end() const {return preamble_end_edge;}
    size_t last_payload_rise() const {return payload_rise_edge;}
    void hold(bool cs,bool clock);
private:
    struct Pins { bool cs,clock,mosi,sample; };
    Driver& d;
    std::vector<Pins> schedule;
    size_t pos=0,preamble_end_edge=0,payload_rise_edge=0;
    SpiReply reply;
    bool idle_cs=true,idle_clock=false;
    void step();
};
