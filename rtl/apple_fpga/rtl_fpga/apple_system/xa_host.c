/* Host adapter for the existing Apple IIe embedded XA assembler.
 * No emulator filesystem or CPU model is needed for ROM generation. */
#include "embedded.h"

#define MAX_FILES 20
static FILE *sources[MAX_FILES];
static int last_char[MAX_FILES], can_unget[MAX_FILES];
static FILE *output;
static int io_failed;

static int source_open(char *name)
{
    for (int i = 0; i < MAX_FILES; ++i) {
        if (!sources[i]) {
            sources[i] = fopen(name, "rb");
            can_unget[i] = 0;
            return sources[i] ? i : -1;
        }
    }
    return -1;
}

static int source_read(int i)
{
    if (i < 0 || i >= MAX_FILES || !sources[i]) return EOF;
    int c = fgetc(sources[i]);
    if (ferror(sources[i])) io_failed = 1;
    if (c != EOF) {
        last_char[i] = c;
        can_unget[i] = 1;
    }
    return c;
}

static void source_unget(int i)
{
    if (i >= 0 && i < MAX_FILES && sources[i] && can_unget[i]) {
        if (ungetc(last_char[i], sources[i]) == EOF) io_failed = 1;
        can_unget[i] = 0;
    }
}

static int output_write(unsigned char c)
{
    if (io_failed || fputc(c, output) == EOF) {
        io_failed = 1;
        return -1;
    }
    return 1;
}

static void source_close(int i)
{
    if (i >= 0 && i < MAX_FILES && sources[i]) {
        if (fclose(sources[i]) != 0) io_failed = 1;
        sources[i] = NULL;
        can_unget[i] = 0;
    }
}

static void log_message(char *message)
{
    if (message) fputs(message, stderr);
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "Usage: %s SOURCE OUTPUT\n", argv[0]);
        return 2;
    }
    output = fopen(argv[2], "wb");
    if (!output) {
        perror(argv[2]);
        return 1;
    }
    const char *files[] = {argv[1]};
    file_hdl_t handler = {
        source_open, source_read, source_unget, output_write, source_close
    };
    int status = assembler_embedded(files, 1, &handler, (void *)log_message, NULL);
    for (int i = 0; i < MAX_FILES; ++i) source_close(i);
    if (fclose(output) != 0) io_failed = 1;
    if (status != Asm_NoError || io_failed) {
        fprintf(stderr, "XA assembly failed: status=%d io=%d\n", status, io_failed);
        remove(argv[2]);
        return 1;
    }
    return 0;
}
