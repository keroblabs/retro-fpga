#pragma once
#include <cstdint>
#include <optional>
#include <array>

struct Request {
    uint16_t address;
    bool read;
    uint8_t data=0;
    bool instruction=false;
};
enum class Owner { Local, Memory, Boot };
struct Mapping {
    Owner owner;
    uint32_t address=0;
    std::optional<uint8_t> local_data;
};

// Assertion-only state, derived solely from CPU transactions, not DUT internals.
struct MmuReference {
    bool boot=true, ramrd=false, ramwr=false, altzp=false, store80=false;
    bool hires=false, page2=false, intcx=false, slot3=false;
    bool lc_read=false, lc_write=false, lc_prewrite=false;
    unsigned lc_half=0, aux=0, slot=0;
    Mapping predict(const Request& r, const std::array<uint8_t,256>& rom) const;
    void commit(const Request& r);
};
