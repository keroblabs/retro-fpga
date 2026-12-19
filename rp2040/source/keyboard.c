#include "keyboard.h"

enum { ESC_NONE, ESC_NUL_PREFIX, ESC_START, ESC_PARAMETERS };
enum { KEY_SEQUENCE_US = 20000 };

void keyboard_flush(keyboard_t *kbd)
{
    kbd->head = kbd->count = 0;
    kbd->in_flight = kbd->after_cr = false;
    kbd->escape = ESC_NONE;
    kbd->sequence_until = 0;
}

void keyboard_input(keyboard_t *kbd, uint8_t ch, uint8_t errors, uint64_t now_us,
                    bool enabled)
{
    ++kbd->input;
    if (errors) {
        ++kbd->errors;
        if (errors & KEYBOARD_UART_OVERRUN)
            ++kbd->overruns;
        // Do not turn framing errors or an interrupted escape/CR sequence
        // into printable input.
        kbd->after_cr = false;
        return;
    }
    if (!enabled) {
        ++kbd->suppressed;
        return;
    }
    if (now_us >= kbd->sequence_until) {
        kbd->escape = ESC_NONE;
        kbd->after_cr = false;
    }
    if (kbd->escape != ESC_NONE) {
        ++kbd->unsupported;
        if (kbd->escape == ESC_START && (ch == '[' || ch == 'O'))
            kbd->escape = ESC_PARAMETERS;
        else if (kbd->escape != ESC_PARAMETERS || (ch >= 0x40 && ch <= 0x7e))
            kbd->escape = ESC_NONE;
        return;
    }
    const bool paired_lf = kbd->after_cr && ch == '\n';
    kbd->after_cr = ch == '\r';
    if (paired_lf)
        return;
    if (ch == 0 || ch == 0x1b) {
        // At this milestone modifiers are not mapped. Discard a possible
        // NUL-prefixed key or escape sequence without leaking its suffix.
        kbd->escape = ch == 0 ? ESC_NUL_PREFIX : ESC_START;
        kbd->sequence_until = now_us + KEY_SEQUENCE_US;
        ++kbd->unsupported;
        return;
    }
    if (kbd->after_cr)
        kbd->sequence_until = now_us + KEY_SEQUENCE_US;

    if (ch >= 'a' && ch <= 'z')
        ch = (uint8_t)(ch - 'a' + 'A');
    else if (ch == '\n')
        ch = '\r';
    else if (ch == 0x7f)
        ch = '\b';
    else if ((ch < ' ' && ch != '\r' && ch != '\b') || ch >= 0x80) {
        ++kbd->unsupported;
        return;
    }

    keyboard_enqueue(kbd, ch);
}

void keyboard_enqueue(keyboard_t *kbd, uint8_t ch)
{
    if (ch >= 0x80) {
        ++kbd->unsupported;
        return;
    }
    if (kbd->count == KEYBOARD_CAPACITY) {
        ++kbd->dropped;
        return;
    }
    kbd->queue[(kbd->head + kbd->count) % KEYBOARD_CAPACITY] = ch;
    if (++kbd->count > kbd->high_water)
        kbd->high_water = kbd->count;
}

bool keyboard_poll(keyboard_t *kbd, bool pending)
{
    if (pending)
        return false;
    if (kbd->in_flight) {
        kbd->head = (uint8_t)((kbd->head + 1u) % KEYBOARD_CAPACITY);
        --kbd->count;
        ++kbd->delivered;
        kbd->in_flight = false;
    }
    return kbd->count != 0;
}

uint8_t keyboard_front(const keyboard_t *kbd)
{
    return kbd->queue[kbd->head];
}