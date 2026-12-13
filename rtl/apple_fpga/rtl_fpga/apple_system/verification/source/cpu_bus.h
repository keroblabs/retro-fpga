#pragma once
#include "Vapple_system.h"
#include "mmu_reference.h"
#include "memory_model.h"
#include "iou_reference.h"
#include <array>
#include <cstdint>
#include <vector>
#include <string>
#include <functional>

class Driver {
public:
    explicit Driver(bool full_timing=false, bool verify_iou=false);
    Vapple_system rtl;
    MmuReference reference;
    IouReference iou;
    void verify_io_outputs() const;
    MemoryModel memory;
    std::vector<uint8_t> expected_memory;
    std::array<uint8_t,256> boot_rom{};
    uint64_t cycles=0, transactions=0, memory_reads=0, memory_writes=0,
             local_cycles=0, boot_reads=0;
    // Optional external pin scheduler, executed immediately before each master edge.
    // No access to expected memory, internal RTL state or CPU response mux.
    std::function<void()> before_tick;
    // Observe completed real memory bus transactions (assertions only).
    std::function<void(const MemoryRequest&)> observe_memory;
    void tick();
    void reset(bool ready=true);
    uint8_t access(Request r, unsigned delay=0, bool premature=false);
    uint8_t read(uint16_t a, bool instruction=false) { return access({a,true,0,instruction}); }
    void write(uint16_t a,uint8_t b=0) { access({a,false,b,false}); }
    void verify_memory() const;
    void report(const std::string& name) const;
    unsigned half_period() const { return half; }
private:
    unsigned half;
    bool check_iou;
};
