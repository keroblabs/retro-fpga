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
    check(argc >= 3 && argc <= 5, "expected backing, payload and optional SLOT=ROM inputs");
    // Do not call rom_firmware_init(), which builds the desktop IOMEM disk ROM.
    for (unsigned slot = 0; slot < 8; ++slot) {
        const uint8_t *bytes = rom_backing_slot_buffer(slot);
        for (unsigned n = 0; bytes && n < ROM_SLOT_SIZE; ++n)
            check(bytes[n] == 0, "nonempty reference slot");
    }
    for (int i=3; i<argc; i++) {
        const unsigned number=(unsigned)(argv[i][0]-'0');
        check((number==4 || number==7) && argv[i][1]=='=',"invalid SLOT=ROM input");
        FILE *rom=fopen(argv[i]+2,"rb");
        check(rom!=NULL,"cannot open assembled slot ROM");
        uint8_t *slot=rom_backing_slot_buffer(number);
        check(slot!=NULL,"missing reference slot");
        const size_t length=fread(slot,1,ROM_SLOT_SIZE,rom);
        check(fgetc(rom)==EOF && !ferror(rom),"wrong slot ROM length");
        if (number==7) {
            check(length==0xf00 && slot[1]==0x20 && slot[3]==0 && slot[5]==3 &&
                  slot[0xfe]==0x9f && slot[0xff]!=0 && slot[0xff]!=0xff,
                  "invalid SD ROM signature or driver vector");
        } else {
            check(length==256 && slot[0]==8 && slot[2]==0x28 && slot[4]==0x58 &&
                  slot[6]==0x70 && slot[8]==0x18 && slot[11]==0x18,"invalid Clock Card signature or entries");
        }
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