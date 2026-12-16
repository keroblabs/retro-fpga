#ifndef rom_download_stream_h
#define rom_download_stream_h

#ifdef __cplusplus
extern "C" {
#endif

#include "types.h"
#include "rom_backing.h"

#define ROM_DOWNLOAD_OPCODE          0x10u
#define ROM_DOWNLOAD_RECORD_COUNT    6u
#define ROM_DOWNLOAD_DATA_SIZE       57344u
#define ROM_DOWNLOAD_PAYLOAD_SIZE    57363u
#define ROM_DOWNLOAD_RESPONSE_LENGTH 0xE013u

typedef struct rom_download_stream_t_
{
    const uint8_t *image;
    uint8_t record_index;
    uint32_t record_offset;
    bool_t end_sent;
    bool_t initialized;
} rom_download_stream_t;

// Start from the prepared controller-side ROM image. Returns FALSE if the
// image has not been prepared or its approved record ranges are invalid.
bool_t rom_download_stream_init(rom_download_stream_t *stream);

// Return one payload byte at a time: six record headers and data ranges,
// followed by END. No destination SRAM is accessed by this module.
bool_t rom_download_stream_next(rom_download_stream_t *stream,
                                uint8_t *next_byte);

#ifdef __cplusplus
}
#endif

#endif /* rom_download_stream_h */
