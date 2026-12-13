#pragma once
#include "mmu_reference.h"
#include <array>
#include <optional>

// Assertion-only IOU state. MMU switches/status remain in MmuReference.
// No internal RTL state is read or forced.
struct IouReference {
    bool text=false, mixed=false, col80=false, altchar=false;
    bool cassette=false, speaker=false;
    std::array<bool,4> annunciator{};
    void commit(const Request& r);
    // Only stable, non-mailbox/non-paddle data with idle SPI is scored.
    // nullopt leaves Phase 1 MMU status assertions in place.
    std::optional<uint8_t> read_value(const Request& r,bool blank,bool cassette_in) const;
    uint16_t outputs(const MmuReference& mmu) const;
};
