#include "hid_input.h"
#include <string.h>

void hid_input_init(hid_input_t *in)
{
    *in = (hid_input_t){.caps_lock = true, .paddle = {128, 128}};
}

// USB boot keyboard usage IDs, US/Apple ANSI layout. Apple Caps Lock
// forces letters uppercase; Shift still selects shifted punctuation.
bool hid_apple_key(uint8_t key, uint8_t mods, bool caps, uint8_t *apple)
{
    const bool shift = (mods & HID_SHIFT_MASK) != 0;
    uint8_t ch;
    if (key >= 0x04 && key <= 0x1d)
        ch = (uint8_t)((caps || shift ? 'A' : 'a') + key - 0x04);
    else if (key >= 0x1e && key <= 0x27)
        ch = (uint8_t)(shift ? "!\"#$%^&*()"[key - 0x1e] : "1234567890"[key - 0x1e]);
    else if (key >= 0x2d && key <= 0x38)
        ch = (uint8_t)(shift ? "_+{}~~:@~<>?"[key - 0x2d] : "-=[]##;'\x60,./"[key - 0x2d]);
    else if (key == 0x64)
        ch = (uint8_t)(shift ? '|' : '\\');
    else if (key >= 0x59 && key <= 0x62)
        ch = (uint8_t)("1234567890"[key - 0x59]);
    else switch (key) {
    case 0x28: case 0x58: ch = 0x0d; break;
    case 0x29: ch = 0x1b; break;
    case 0x2a: case 0x50: ch = 0x08; break;
    case 0x2b: ch = 0x09; break;
    case 0x2c: ch = ' '; break;
    case 0x4c: ch = 0x7f; break;
    case 0x4f: ch = 0x15; break;
    case 0x51: ch = 0x0a; break;
    case 0x52: ch = 0x0b; break;
    case 0x54: ch = '/'; break;
    case 0x55: ch = '*'; break;
    case 0x56: ch = '-'; break;
    case 0x57: ch = '+'; break;
    case 0x63: ch = '.'; break;
    case 0x64: ch = shift ? '|' : '\\'; break;
    default: return false;
    }
    if (mods & HID_CTRL_MASK) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= '@' && ch <= '_'))
            ch &= 0x1f;
        else if (ch == ' ')
            ch = 0;
        else if (ch == '?')
            ch = 0x7f;
    }
    *apple = ch;
    return true;
}

static bool contains(const uint8_t keys[6], uint8_t key)
{
    for (unsigned i = 0; i < 6; ++i)
        if (keys[i] == key) return true;
    return false;
}

void hid_input_keyboard(hid_input_t *in, keyboard_t *queue, uint8_t mods,
                        const uint8_t keys[6], uint64_t now, bool enabled)
{
    // Bad rollover snapshots must not invent releases or repeated presses.
    for (unsigned i = 0; i < 6; ++i)
        if (keys[i] >= 1 && keys[i] <= 3) return;
    in->modifiers = mods;
    if (!enabled || !contains(keys, in->repeat_key) || (mods & HID_GUI_MASK))
        in->repeat_key = 0;
    for (unsigned i = 0; i < 6; ++i) {
        const uint8_t key = keys[i];
        bool duplicate = false;
        for (unsigned j = 0; j < i; ++j) duplicate |= keys[j] == key;
        if (!key || duplicate || contains(in->keys, key)) continue;
        if (key == 0x39) {
            in->caps_lock = !in->caps_lock;
            continue;
        }
        if (!enabled) { ++queue->suppressed; continue; }
        if (mods & HID_GUI_MASK) {
            switch (key) {
            case 0x0d: // Win+J
                in->mode = INPUT_JOYSTICK;
                in->paddle[0] = in->paddle[1] = 128;
                break;
            case 0x13: // Win+P; center even when already in paddle mode
                in->mode = INPUT_PADDLE;
                in->paddle[0] = in->paddle[1] = 128;
                break;
            case 0x15: // Win+R / Win+Left Alt+R
                in->reset = mods & HID_ALT_LEFT ? INPUT_RESET_COLD : INPUT_RESET_CPU;
                in->repeat_key = 0;
                break;
            default: break;
            }
            continue;
        }
        uint8_t apple;
        ++queue->input;
        if (hid_apple_key(key, mods, in->caps_lock, &apple)) {
            keyboard_enqueue(queue, apple);
            in->repeat_key = key;
            in->repeat_at = now + HID_REPEAT_DELAY_US;
        } else {
            ++queue->unsupported;
        }
    }
    memcpy(in->keys, keys, sizeof(in->keys));
}

static uint8_t clamp(int value)
{
    return (uint8_t)(value < 0 ? 0 : value > 255 ? 255 : value);
}

void hid_input_mouse(hid_input_t *in, uint8_t buttons, int8_t x, int8_t y,
                     uint64_t now, bool enabled)
{
    in->mouse_buttons = buttons & 3u;
    if (!enabled) return;
    const int center_x = in->mode == INPUT_JOYSTICK ? 128 : in->paddle[0];
    const int center_y = in->mode == INPUT_JOYSTICK ? 128 : in->paddle[1];
    const int scale = in->mode == INPUT_JOYSTICK ? 12 : 1;
    in->paddle[0] = clamp(center_x + scale * x);
    in->paddle[1] = clamp(center_y + scale * y);
    in->mouse_at = now;
}

void hid_input_tick(hid_input_t *in, keyboard_t *queue, uint64_t now, bool enabled)
{
    if (in->mode == INPUT_JOYSTICK && now - in->mouse_at >= HID_MOUSE_IDLE_US)
        in->paddle[0] = in->paddle[1] = 128;
    if (!enabled) {
        in->repeat_key = 0;
        return;
    }
    if (in->repeat_key && now >= in->repeat_at) {
        uint8_t apple;
        if (hid_apple_key(in->repeat_key, in->modifiers, in->caps_lock, &apple) &&
            queue->count < KEYBOARD_CAPACITY)
            keyboard_enqueue(queue, apple);
        in->repeat_at = now + HID_REPEAT_PERIOD_US;
    }
}

void hid_input_keyboard_removed(hid_input_t *in)
{
    in->modifiers = in->repeat_key = 0;
    memset(in->keys, 0, sizeof(in->keys));
}

void hid_input_mouse_removed(hid_input_t *in)
{
    in->mouse_buttons = 0;
    if (in->mode == INPUT_JOYSTICK)
        in->paddle[0] = in->paddle[1] = 128;
}

// Modifier-only keys, caps lock and host-only shortcuts do not generate
// Apple keyboard matrix characters. Check every held key, not repeat_key.
bool hid_input_any_key_down(const hid_input_t *in)
{
    if (in->modifiers & HID_GUI_MASK)
        return false;
    for (unsigned i = 0; i < 6; ++i) {
        uint8_t apple;
        if (hid_apple_key(in->keys[i], in->modifiers, in->caps_lock, &apple))
            return true;
    }
    return false;
}

uint8_t hid_input_buttons(const hid_input_t *in)
{
    return (uint8_t)(in->mouse_buttons |
        ((in->modifiers & HID_ALT_LEFT) ? 1u : 0u) |
        ((in->modifiers & HID_ALT_RIGHT) ? 2u : 0u));
}
