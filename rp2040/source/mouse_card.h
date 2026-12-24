#ifndef RETRO_RP2040_MOUSE_CARD_H
#define RETRO_RP2040_MOUSE_CARD_H
#include <stdbool.h>
#include <stdint.h>

// Apple Mouse Interface commands, matching apple_c_emulator/mouse_spi.c.
enum {
    MOUSE_CLAMP=1, MOUSE_INIT, MOUSE_SERVE, MOUSE_READ, MOUSE_CLEAR,
    MOUSE_POS, MOUSE_HOME, MOUSE_SET, MOUSE_COUT, MOUSE_CIN,
    MOUSE_ON=1, MOUSE_IRQ_MOVE=2, MOUSE_IRQ_BUTTON=4, MOUSE_IRQ_VBL=8,
    MOUSE_MOVED=32, MOUSE_PREV_BUTTON=64, MOUSE_BUTTON=128,
    MOUSE_IRQ_MASK=14,
};
typedef struct {
    uint16_t x, y, min_x, max_x, min_y, max_y;
    uint8_t mode, irq, cin_index;
    bool moved, button, last_button, physical_button;
    char basic[25];
} mouse_card_t;

void mouse_card_reset(mouse_card_t *m);
void mouse_card_input(mouse_card_t *m, uint8_t buttons, int8_t dx, int8_t dy);
void mouse_card_vbl(mouse_card_t *m);
unsigned mouse_card_params(uint8_t command);
unsigned mouse_card_execute(mouse_card_t *m, uint8_t command, const uint8_t *in,
                            uint8_t *out);
#endif
