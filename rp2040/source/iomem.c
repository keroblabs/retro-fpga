#include "iomem.h"
#include "protocol.h"

void iomem_init(iomem_t *io, rom_image_t image)
{
    *io = (iomem_t){.image = image, .image_available = rom_download_validate(&image)};
}

iomem_event_t iomem_deadline(const iomem_t *io, uint64_t now_us)
{
    if (io->phase == IOMEM_IDLE || io->phase == IOMEM_RECEIVE)
        return IOMEM_NO_EVENT;
    if (io->command == IOMEM_BOOT_DOWNLOAD && now_us - io->active_since >= IOMEM_BOOT_TIMEOUT_US)
        return IOMEM_BOOT_TIMEOUT;
    return now_us - io->byte_since >= IOMEM_BYTE_TIMEOUT_US
        ? IOMEM_BYTE_TIMEOUT : IOMEM_NO_EVENT;
}

iomem_event_t iomem_step(iomem_t *io, uint64_t now_us, iomem_frame_fn frame,
                         void *ctx)
{
    const iomem_event_t deadline = iomem_deadline(io, now_us);
    if (deadline != IOMEM_NO_EVENT)
        return deadline;

    spi_reply_t reply;
    switch (io->phase) {
    case IOMEM_IDLE:
        if (!frame(ctx, SPI_POLL, 0, &reply))
            return IOMEM_LINK_UNREADY;
        if (reply.flags & SPI_FLAG_RESPONSE)
            return IOMEM_UNEXPECTED_PENDING;
        if (reply.flags & SPI_FLAG_REQUEST) {
            io->phase = IOMEM_RECEIVE;
            return IOMEM_NO_EVENT;
        }
        return IOMEM_IDLE_POLL;

    case IOMEM_RECEIVE:
        if (!frame(ctx, SPI_APL2CTRL, 0, &reply))
            return IOMEM_BAD_FRAME;
        if (!(reply.flags & SPI_FLAG_REQUEST)) {
            io->phase = IOMEM_IDLE;
            return IOMEM_NO_EVENT;
        }
        if (reply.flags & SPI_FLAG_RESPONSE)
            return IOMEM_UNEXPECTED_PENDING;
        io->command = reply.data;
        io->ack = io->command == IOMEM_BOOT_DOWNLOAD ? IOMEM_ACK : IOMEM_UNKNOWN;
        ++io->commands;
        io->consumed = io->accepted = 0;
        io->active_since = io->byte_since = now_us;
        io->phase = IOMEM_WAIT_FREE;
        return io->ack == IOMEM_ACK ? IOMEM_BOOT_STARTED : IOMEM_NO_EVENT;

    case IOMEM_WAIT_FREE:
    case IOMEM_WAIT_CONSUMED:
        if (!frame(ctx, SPI_POLL, 0, &reply))
            return IOMEM_BAD_FRAME;
        // The v1 loader sends no parameters. A new request in an active
        // response could also indicate that the FPGA reset independently.
        if (reply.flags & SPI_FLAG_REQUEST)
            return IOMEM_UNEXPECTED_PENDING;
        if (reply.flags & SPI_FLAG_RESPONSE)
            return IOMEM_NO_EVENT;
        if (io->phase == IOMEM_WAIT_CONSUMED) {
            // Apple may have consumed the write before the first poll.
            const uint32_t latency = (uint32_t)(now_us - io->written_at);
            if (latency > io->max_latency_us)
                io->max_latency_us = latency;
            ++io->consumed;
            const uint32_t total = io->command != IOMEM_BOOT_DOWNLOAD ? 1u :
                1u + (io->image_available ? ROM_RESPONSE_SIZE : ROM_ENVELOPE_SIZE);
            if (io->consumed == total) {
                io->phase = IOMEM_IDLE;
                return io->command == IOMEM_BOOT_DOWNLOAD ? IOMEM_BOOT_FINISHED : IOMEM_NO_EVENT;
            }
            io->byte_since = now_us;
        }
        // The clear poll also authorizes the next write. No other RP2040
        // context can fill this mailbox before the following scheduler pass.
        io->phase = IOMEM_SEND;
        return IOMEM_NO_EVENT;

    case IOMEM_SEND: {
        uint8_t data = io->ack;
        if (io->consumed && (io->command != IOMEM_BOOT_DOWNLOAD ||
            !rom_download_byte(&io->image, io->image_available, io->consumed - 1, &data)))
            return IOMEM_BAD_STATE;
        if (!frame(ctx, SPI_CTRL2APL, data, &reply))
            return IOMEM_BAD_FRAME;
        if (reply.flags & (SPI_FLAG_RESPONSE | SPI_FLAG_REQUEST))
            return IOMEM_UNEXPECTED_PENDING;
        ++io->accepted;
        io->written_at = now_us;
        io->phase = IOMEM_WAIT_CONSUMED;
        return IOMEM_NO_EVENT;
    }
    }
    return IOMEM_BAD_STATE;
}