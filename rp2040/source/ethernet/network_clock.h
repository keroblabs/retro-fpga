#ifndef RETRO_NETWORK_CLOCK_H
#define RETRO_NETWORK_CLOCK_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// UTC anchored to the RP2040's monotonic microsecond counter. Never alter
// the scheduler clock or the Apple CPU reset/boot path.
typedef struct {
    uint64_t utc_us, anchor_us;
    bool valid;
} network_clock_t;

bool network_clock_sync(network_clock_t *clock, uint64_t now_us,
                        uint32_t ntp_seconds, uint32_t ntp_fraction);
bool network_clock_read(const network_clock_t *clock, uint64_t now_us,
                        uint64_t *unix_us);
void network_clock_format(uint64_t unix_us, char *out, size_t size);
#endif
