#ifndef RETRO_RP2040_IOMEM_H
#define RETRO_RP2040_IOMEM_H

#include "rom_download.h"
#include "spi_link.h"
#include "protocol.h"
#include "mouse_card.h"

typedef bool (*iomem_frame_fn)(void *ctx, uint8_t selector, uint8_t data,
                               spi_reply_t *reply);

typedef bool (*iomem_clock_fn)(uint64_t now_us, uint64_t *unix_us);

typedef enum {
    IOMEM_IDLE, IOMEM_RECEIVE, IOMEM_MOUSE_PARAMS, IOMEM_WAIT_FREE, IOMEM_SEND, IOMEM_WAIT_CONSUMED,
} iomem_phase_t;

typedef enum {
    IOMEM_NO_EVENT, IOMEM_IDLE_POLL, IOMEM_BOOT_STARTED, IOMEM_BOOT_FINISHED,
    IOMEM_LINK_UNREADY, IOMEM_BAD_FRAME, IOMEM_UNEXPECTED_PENDING,
    IOMEM_BYTE_TIMEOUT, IOMEM_BOOT_TIMEOUT, IOMEM_BAD_STATE,
} iomem_event_t;

typedef struct {
    rom_image_t image;
    bool image_available;
    iomem_phase_t phase;
    uint8_t command, ack;
    iomem_clock_fn clock_read;
    uint8_t clock_response[CLOCK_RESPONSE_SIZE];
    uint8_t clock_length;
    mouse_card_t mouse;
    uint8_t mouse_params[5], mouse_response[5];
    uint8_t mouse_expected, mouse_received, mouse_length;
    bool sent_mouse_irq, vbl_valid, mouse_irq_inhibit, mouse_irq_once;
    uint8_t vbl_count, last_mouse_serve;
    // Lifetime diagnostic counters; INIT and CPU reset do not erase them.
    uint32_t mouse_calls[MOUSE_CIN+1];
    uint32_t mouse_vbl_edges, mouse_irq_asserts, mouse_irq_releases;

    uint64_t next_vbl_poll;
    uint32_t commands, accepted, consumed, max_latency_us;
    uint64_t active_since, byte_since, written_at;
} iomem_t;

void iomem_init(iomem_t *io, rom_image_t image);
void iomem_set_clock_source(iomem_t *io, iomem_clock_fn read);
iomem_event_t iomem_deadline(const iomem_t *io, uint64_t now_us);
iomem_event_t iomem_step(iomem_t *io, uint64_t now_us, iomem_frame_fn frame,
                         void *ctx);

#endif