#include "hex_loader.h"

int8_t hex_loader_image(const char* hexFileName, uint8_t *mem, uint32_t mem_size, bool_t intel_format)
{
    FILE *pFwFile = fopen(hexFileName, "r");

    if(NULL != pFwFile) {
        char     *line           = NULL;
        size_t   len             = 0;
        uint32_t mem_byte_offset = 0;

        while (-1 != getline(&line, &len, pFwFile)) {
            const char *startMark       = ":";
            uint8_t    byteCount        = 0;
            uint16_t   addrOffset       = 0;
            uint8_t    recordType       = 0;
            uint8_t    readChecksum     = 0;
            uint8_t    calcChecksum     = 0;
            uint16_t   val              = 0;
            uint8_t    i                = 0;
            char       valStr[3]        = {0};
            uint16_t   header[6]        = {0};

            // Validate the line starts with the expected format
            if(0 != memcmp(startMark, &line[0], 1)) {
                fclose(pFwFile);
                return -1;
            }

            // Read every field from the header easily
            for(i = 0; i < 4; ++i) {
                memcpy(&valStr, &line[1+i*2], 2);
                val = (uint8_t)strtol(valStr, NULL, 16);

                header[i] = val;
                calcChecksum += val;
            }

            // Extract info from the header
            byteCount = header[0];

            addrOffset = header[1];
            addrOffset <<= 8;
            addrOffset += header[2];

            recordType = header[3];

            // Read the checksum value to validate against
            memcpy(&valStr, &line[9+byteCount*2], 2);
            readChecksum = (uint8_t)strtol(valStr, NULL, 16);

            // Read the payload and write it to ROM memory, updating the checksum
            for(i = 0; i < byteCount; ++i) {
                memcpy(valStr, &line[9+i*2], 2);
                val = (uint8_t)strtol(valStr, NULL, 16);
                calcChecksum += val;

                memcpy(&mem[mem_byte_offset++], &val, 1);

                // If offset goes beyond the actual rom size, stop writing to memory to avoid corrupting other sections
                if(mem_byte_offset > mem_size)
                    break;
            }

            // After all bytes sum'd up, calculate the curresponding one's complement
            calcChecksum = ~calcChecksum;

            // If Intel format, then convert it to two's complement
            if(intel_format == TRUE) {
                calcChecksum += 1;
            }

            // If there is a mismatch in the checksums, abort.
            if(readChecksum != calcChecksum) {
                fclose(pFwFile);
                return -1;
            }
        }

        fclose(pFwFile);
        return 0;
    }

    return -1;
}
