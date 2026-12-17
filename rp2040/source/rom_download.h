#ifndef RETRO_RP2040_ROM_DOWNLOAD_H
#define RETRO_RP2040_ROM_DOWNLOAD_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    const uint8_t *payload;
    uint32_t length;
    uint32_t crc32;
    uint32_t source_sha_prefix;
} rom_image_t;

bool rom_download_validate(const rom_image_t *image);
// Indexed after the IOMEM ACK. Callers advance only on observed consumption.
bool rom_download_byte(const rom_image_t *image, bool available, uint32_t index,
                       uint8_t *data);

#endif