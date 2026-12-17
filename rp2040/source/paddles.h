#ifndef RETRO_RP2040_PADDLES_H
#define RETRO_RP2040_PADDLES_H

#include <stdbool.h>
#include <stdint.h>

enum { PADDLE_SETUP_FRAMES = 5 };
bool paddles_frame(unsigned index, uint8_t *selector, uint8_t *value);

#endif