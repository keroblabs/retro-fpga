#include "mouse_card.h"
#include <stdio.h>

static uint16_t clamp(int32_t value, uint16_t lo, uint16_t hi)
{
    return value < lo ? lo : value > hi ? hi : (uint16_t)value;
}

static void position(mouse_card_t *m, int32_t x, int32_t y)
{
    m->x = clamp(x, m->min_x, m->max_x);
    m->y = clamp(y, m->min_y, m->max_y);
}

void mouse_card_reset(mouse_card_t *m)
{
    const bool physical = m->physical_button;
    *m = (mouse_card_t){.max_x=1023, .max_y=1023, .cin_index=0xff,
                       .physical_button=physical};
}

void mouse_card_input(mouse_card_t *m, uint8_t buttons, int8_t dx, int8_t dy)
{
    // Only the left USB button maps to the single Apple mouse button.
    m->physical_button = (buttons & 1u) != 0;
    if (!(m->mode & MOUSE_ON)) return;
    const uint16_t old_x=m->x, old_y=m->y;
    position(m, (int32_t)m->x+dx, (int32_t)m->y+dy);
    if (m->x!=old_x || m->y!=old_y) {
        m->moved=true;
        m->irq |= m->mode & MOUSE_IRQ_MOVE;
    }
    if (m->physical_button!=m->button)
        m->irq |= m->mode & MOUSE_IRQ_BUTTON;
    m->button=m->physical_button;
}

void mouse_card_vbl(mouse_card_t *m)
{
    // As in the reference, VBL is independently enabled by bit 3.
    m->irq |= m->mode & MOUSE_IRQ_VBL;
}

unsigned mouse_card_params(uint8_t command)
{
    switch (command) {
    case MOUSE_SET: case MOUSE_COUT: return 1;
    case MOUSE_POS: return 4;
    case MOUSE_CLAMP: return 5;
    default: return 0;
    }
}

static void coordinates(const mouse_card_t *m, uint8_t *out)
{
    out[0]=(uint8_t)m->x; out[1]=(uint8_t)m->y;
    out[2]=(uint8_t)(m->x>>8); out[3]=(uint8_t)(m->y>>8);
}

unsigned mouse_card_execute(mouse_card_t *m, uint8_t command, const uint8_t *in,
                            uint8_t *out)
{
    switch (command) {
    case MOUSE_INIT:
        mouse_card_reset(m);
        break;
    case MOUSE_SET: case MOUSE_COUT:
        m->mode=in[0] & (command==MOUSE_COUT ? MOUSE_ON : 0x0f);
        if (!m->mode) {
            mouse_card_reset(m);
        } else {
            m->irq &= m->mode & MOUSE_IRQ_MASK;
            m->cin_index=0xff;
            if (m->mode & MOUSE_ON) m->button=m->physical_button;
            else m->button=m->last_button=false;
        }
        break;
    case MOUSE_SERVE:
        out[0]=m->irq; m->irq=0;
        return 1;
    case MOUSE_READ:
        coordinates(m,out);
        out[4]=m->irq | (m->moved?MOUSE_MOVED:0) | (m->button?MOUSE_BUTTON:0) |
               (m->last_button?MOUSE_PREV_BUTTON:0);
        m->moved=false; m->last_button=m->button;
        return 5;
    case MOUSE_CLEAR:
        position(m,0,0); m->moved=false;
        break;
    case MOUSE_POS: case MOUSE_CLAMP: {
        const uint16_t a=(uint16_t)((in[2]<<8)|in[0]);
        const uint16_t b=(uint16_t)((in[3]<<8)|in[1]);
        if (command==MOUSE_POS) {
            position(m,a,b); coordinates(m,out);
            return 4;
        }
        const uint16_t lo=a<b?a:b, hi=a<b?b:a;
        if (in[4]==0) { m->min_x=lo; m->max_x=hi; }
        else { m->min_y=lo; m->max_y=hi; }
        position(m,m->x,m->y);
        break;
    }
    case MOUSE_HOME:
        position(m,m->min_x,m->min_y);
        break;
    case MOUSE_CIN:
        if (!(m->mode & MOUSE_ON)) { out[0]=0; return 1; }
        if (m->cin_index==0xff) {
            snprintf(m->basic,sizeof m->basic,"%u,%u,+%u\r",
                     (unsigned)m->x,(unsigned)m->y,(unsigned)m->button);
            m->cin_index=0;
        }
        out[0]=(uint8_t)m->basic[m->cin_index++];
        if (!out[0]) m->cin_index=0xff;
        return 1;
    }
    return 0;
}
