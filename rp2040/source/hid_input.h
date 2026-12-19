#ifndef RETRO_RP2040_HID_INPUT_H
#define RETRO_RP2040_HID_INPUT_H

#include "keyboard.h"

enum {
    HID_CTRL_MASK = 0x11, HID_SHIFT_MASK = 0x22,
    HID_ALT_LEFT = 0x04, HID_ALT_RIGHT = 0x40, HID_GUI_MASK = 0x88,
    HID_MOUSE_IDLE_US = 50000, HID_REPEAT_DELAY_US = 500000,
    HID_REPEAT_PERIOD_US = 75000,
};
typedef enum { INPUT_PADDLE, INPUT_JOYSTICK } input_mode_t;
typedef enum { INPUT_RESET_NONE, INPUT_RESET_CPU, INPUT_RESET_COLD } input_reset_t;
typedef struct {
    input_mode_t mode;
    input_reset_t reset;
    bool caps_lock;
    uint8_t modifiers, mouse_buttons;
    uint8_t paddle[2], keys[6], repeat_key;
    uint64_t repeat_at, mouse_at;
} hid_input_t;

void hid_input_init(hid_input_t *input);
bool hid_apple_key(uint8_t key, uint8_t modifiers, bool caps, uint8_t *apple);
void hid_input_keyboard(hid_input_t *input, keyboard_t *queue, uint8_t mods,
                        const uint8_t keys[6], uint64_t now, bool enabled);
void hid_input_mouse(hid_input_t *input, uint8_t buttons, int8_t x, int8_t y,
                     uint64_t now, bool enabled);
void hid_input_tick(hid_input_t *input, keyboard_t *queue, uint64_t now, bool enabled);
void hid_input_keyboard_removed(hid_input_t *input);
void hid_input_mouse_removed(hid_input_t *input);
bool hid_input_any_key_down(const hid_input_t *input);
uint8_t hid_input_buttons(const hid_input_t *input);
#endif
