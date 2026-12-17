#include "rom_download.h"
#include "protocol.h"
#include <string.h>

static uint32_t crc32(const uint8_t *data, uint32_t length)
{
    uint32_t crc = UINT32_MAX;
    for (uint32_t i = 0; i < length; ++i) {
        crc ^= data[i];
        for (unsigned b = 0; b < 8; ++b)
            crc = (crc >> 1) ^ ((crc & 1u) ? 0xedb88320u : 0u);
    }
    return ~crc;
}

bool rom_download_validate(const rom_image_t *image)
{
    static const uint8_t headers[][3] = {
        {0x01, 0x10, 0x10}, {0x01, 0x20, 0x10}, {0x01, 0x40, 0x40},
        {0x01, 0x80, 0x40}, {0x09, 0xd0, 0x10}, {0x01, 0xd0, 0x30},
    };
    if (!image->payload || image->length != ROM_PAYLOAD_SIZE)
        return false;

    const uint8_t *payload = image->payload;
    uint32_t offset = 0;
    for (unsigned i = 0; i < sizeof(headers) / sizeof(headers[0]); ++i) {
        const uint32_t bytes = sizeof(headers[0]) + 256u * headers[i][2];
        if (bytes >= image->length - offset ||
            memcmp(payload + offset, headers[i], sizeof(headers[0])) != 0)
            return false;
        offset += bytes;
    }
    return offset == image->length - 1 && payload[offset] == 0 &&
           payload[offset - 4] == (uint8_t)ROM_RESET_VECTOR &&
           payload[offset - 3] == (ROM_RESET_VECTOR >> 8) &&
           crc32(payload, image->length) == image->crc32;
}

bool rom_download_byte(const rom_image_t *image, bool available, uint32_t index,
                       uint8_t *data)
{
    const uint32_t length = available ? image->length : 0u;
    switch (index) {
    case 0: *data = available ? ROM_STATUS_OK : ROM_STATUS_UNAVAILABLE; break;
    case 1: *data = (uint8_t)(length >> 8); break;
    case 2: *data = (uint8_t)length; break;
    default:
        index -= ROM_ENVELOPE_SIZE;
        if (index >= length)
            return false;
        *data = image->payload[index];
        break;
    }
    return true;
}