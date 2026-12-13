#pragma once
#include <cstdint>
#include <vector>
constexpr uint32_t backing_size=0x110000;
struct MemoryRequest {
    uint32_t address;
    bool read;
    uint8_t data;
};
class MemoryModel {
public:
    MemoryModel();
    // Only the bus presented by production RTL determines this operation.
    uint8_t respond(const MemoryRequest& request);
    const std::vector<uint8_t>& bytes() const { return memory; }
private:
    std::vector<uint8_t> memory;
};
uint8_t initial_byte(uint32_t address);
