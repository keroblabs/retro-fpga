#pragma once
#include <cstdint>
#include <optional>
#include <array>

namespace boot_prom {
constexpr unsigned base=0xfee0, size=0x10000-base;
constexpr unsigned nmi_vector=0xfffa, reset_vector=0xfffc;
using Image=std::array<uint8_t,size>;

inline uint16_t word_at(const Image& rom,unsigned address) {
    const unsigned offset=address-base;
    return uint16_t(rom[offset] | unsigned(rom[offset+1])<<8);
}
}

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
    Mapping predict(const Request& r, const boot_prom::Image& rom) const;
    void commit(const Request& r);
};
