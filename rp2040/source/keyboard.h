#ifndef RETRO_RP2040_KEYBOARD_H
#define RETRO_RP2040_KEYBOARD_H

#include <stdbool.h>
#include <stdint.h>

enum {
    KEYBOARD_CAPACITY = 64,
    KEYBOARD_UART_FRAMING = 1u << 0,
    KEYBOARD_UART_OVERRUN = 1u << 3,
};

typedef struct {
    uint8_t queue[KEYBOARD_CAPACITY];
    uint8_t head, count, high_water;
    bool in_flight, after_cr;
    uint8_t escape;
    uint64_t sequence_until;
    uint32_t input, suppressed, unsupported, dropped, errors, overruns, delivered;
} keyboard_t;

void keyboard_flush(keyboard_t *kbd);
void keyboard_input(keyboard_t *kbd, uint8_t ch, uint8_t errors, uint64_t now_us,
                    bool enabled);
void keyboard_enqueue(keyboard_t *kbd, uint8_t ch);
bool keyboard_poll(keyboard_t *kbd, bool pending);
uint8_t keyboard_front(const keyboard_t *kbd);

#endif