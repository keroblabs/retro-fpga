#include "boot-download-v1.h"
#include "rom_download_stream.h"
#include <stdio.h>
#include <stdlib.h>

static void check(int ok, const char *what)
{
    if (!ok) {
        fprintf(stderr, "ROM parity: %s\n", what);
        exit(EXIT_FAILURE);
    }
}

int main(int argc, char **argv)
{
    check(argc == 3 || argc == 4, "expected backing, payload and optional SD ROM");
    // Do not call rom_firmware_init(), which builds the desktop IOMEM disk ROM.
    for (unsigned slot = 0; slot < 8; ++slot) {
        const uint8_t *bytes = rom_backing_slot_buffer(slot);
        for (unsigned n = 0; bytes && n < ROM_SLOT_SIZE; ++n)
            check(bytes[n] == 0, "nonempty reference slot");
    }
    if (argc == 4) {
        FILE *rom = fopen(argv[3], "rb");
        check(rom != NULL, "cannot open assembled SD ROM");
        uint8_t *slot = rom_backing_slot_buffer(7);
        check(slot != NULL, "missing reference slot 7");
        size_t length = fread(slot, 1, ROM_SLOT_SIZE, rom);
        check(length == 0xf00 && fgetc(rom) == EOF && !ferror(rom), "invalid SD ROM length");
        check(slot[1] == 0x20 && slot[3] == 0 && slot[5] == 3 && slot[0xfe] == 0x9f &&
              slot[0xff] != 0 && slot[0xff] != 0xff, "invalid SD ROM disk signature or driver vector");
        fclose(rom);
    }
    rom_backing_init();
    FILE *backing = fopen(argv[1], "rb");
    check(backing != NULL, "cannot open canonical backing image");
    const uint8_t *reference = rom_backing_data();
    check(reference != NULL, "desktop backing unavailable");
    for (unsigned n = 0; n < ROM_BACKING_SIZE; ++n)
        check(fgetc(backing) == reference[n], "canonical backing byte differs");
    check(fgetc(backing) == EOF && !ferror(backing), "wrong backing length");
    fclose(backing);

    FILE *payload = fopen(argv[2], "rb");
    check(payload != NULL, "cannot open generated payload");
    rom_download_stream_t stream;
    check(rom_download_stream_init(&stream), "desktop stream unavailable");
    unsigned n = 0;
    uint8_t byte;
    while (rom_download_stream_next(&stream, &byte)) {
        check(n < BOOT_DOWNLOAD_V1_LENGTH && byte == boot_download_v1[n],
              "generated C array differs from the desktop stream");
        check(fgetc(payload) == byte, "generated binary differs from desktop stream");
        ++n;
    }
    check(n == BOOT_DOWNLOAD_V1_LENGTH && fgetc(payload) == EOF && !ferror(payload),
          "wrong stream length");
    fclose(payload);
    return EXIT_SUCCESS;
}