#include "memory_model.h"
#include <stdexcept>

uint8_t initial_byte(uint32_t address) {
    uint32_t v=address+0x6502a113u;
    v=(v^(v>>16))*0x7feb352du;
    v=(v^(v>>15))*0x846ca68bu;
    return uint8_t(v^(v>>16));
}
MemoryModel::MemoryModel():memory(backing_size) {
    for (uint32_t i=0;i<backing_size;++i) memory[i]=initial_byte(i);
}
uint8_t MemoryModel::respond(const MemoryRequest& r) {
    if (r.address>=memory.size()) throw std::runtime_error("backing address out of range");
    if (!r.read) memory[r.address]=r.data;
    return memory[r.address];
}
