#include "iomem.h"
#include "protocol.h"
#include "ethernet/network_clock.h"

void iomem_init(iomem_t *io, rom_image_t image)
{
    *io = (iomem_t){.image = image, .image_available = rom_download_validate(&image)};
    mouse_card_reset(&io->mouse);
}

void iomem_set_clock_source(iomem_t *io, iomem_clock_fn read)
{
    io->clock_read=read;
}

static void snapshot_clock(iomem_t *io, uint64_t now_us)
{
    uint64_t utc_us;
    io->clock_response[0]=0;
    io->clock_length=1; // unsynchronized: empty NUL-terminated result
    if (!io->clock_read || !io->clock_read(now_us,&utc_us)) return;
    network_calendar_t c;
    network_clock_calendar(utc_us,&c);
    const unsigned fields[]={c.month,c.weekday,c.day,c.hour,c.minute,c.second};
    for (unsigned i=0; i<6; i++) {
        io->clock_response[3*i]=(uint8_t)(0xb0u+fields[i]/10u);
        io->clock_response[3*i+1]=(uint8_t)(0xb0u+fields[i]%10u);
        io->clock_response[3*i+2]=i==5?0:0xacu;
    }
    io->clock_length=CLOCK_RESPONSE_SIZE;
}

static bool mouse_command(uint8_t cmd)
{
    return cmd >= IOMEM_MOUSE_BASE+MOUSE_CLAMP && cmd <= IOMEM_MOUSE_BASE+MOUSE_CIN;
}

static void execute_mouse(iomem_t *io)
{
    const bool vbl_enabled = (io->mouse.mode & MOUSE_IRQ_VBL) != 0;
    const uint8_t cmd=io->command-IOMEM_MOUSE_BASE;
    ++io->mouse_calls[cmd];
    io->mouse_length=(uint8_t)mouse_card_execute(&io->mouse,
        cmd,io->mouse_params,io->mouse_response);
    if (cmd==MOUSE_SERVE) {
        io->last_mouse_serve=io->mouse_response[0];
        // One-shot diagnostic: keep the actual interrupt asserted until
        // it is serviced, then inhibit subsequent assertions. Pending
        // causes and ordinary Mouse Card reads still behave normally.
        if (io->mouse_irq_once && io->sent_mouse_irq) {
            io->mouse_irq_once=false;
            io->mouse_irq_inhibit=true;
        }
    }
    if (vbl_enabled != ((io->mouse.mode & MOUSE_IRQ_VBL) != 0)) {
        io->vbl_valid=false;
        io->next_vbl_poll=0;
    }
    io->phase=IOMEM_WAIT_FREE;
}

static uint32_t response_size(const iomem_t *io)
{
    if (io->command==IOMEM_BOOT_DOWNLOAD)
        return 1u+(io->image_available?ROM_RESPONSE_SIZE:ROM_ENVELOPE_SIZE);
    if (io->command==IOMEM_GET_CLOCK)
        return 1u+io->clock_length;
    if (mouse_command(io->command)) return 1u+io->mouse_length;
    return 1u;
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
    // Acknowledge SERVE/SET/INIT only after the wire IRQ level is updated.
    // Keep SPI level changes out of the byte handshake itself.
    const bool want_irq=io->mouse.irq!=0 && !io->mouse_irq_inhibit;
    if ((io->phase==IOMEM_IDLE || io->phase==IOMEM_WAIT_FREE) &&
        io->sent_mouse_irq != want_irq) {
        if (!frame(ctx,SPI_MOUSE_IRQ,want_irq,&reply))
            return IOMEM_BAD_FRAME;
        io->sent_mouse_irq=want_irq;
        if (want_irq) ++io->mouse_irq_asserts;
        else ++io->mouse_irq_releases;
        return IOMEM_NO_EVENT;
    }
    switch (io->phase) {
    case IOMEM_IDLE:
        // Sample the real FPGA vertical-blank counter, not a software 60Hz
        // timer. A counter change survives a brief busy mailbox window.
        if ((io->mouse.mode & MOUSE_IRQ_VBL) && now_us>=io->next_vbl_poll) {
            if (!frame(ctx,SPI_VBL_COUNT,0,&reply)) return IOMEM_BAD_FRAME;
            if (io->vbl_valid && reply.data!=io->vbl_count) {
                io->mouse_vbl_edges+=(uint8_t)(reply.data-io->vbl_count);
                mouse_card_vbl(&io->mouse);
            }
            io->vbl_valid=true;
            io->vbl_count=reply.data;
            io->next_vbl_poll=now_us+500u;
            return IOMEM_NO_EVENT;
        }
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
        io->ack = (io->command == IOMEM_BOOT_DOWNLOAD || io->command == IOMEM_GET_CLOCK || mouse_command(io->command))
            ? IOMEM_ACK : IOMEM_UNKNOWN;
        if (io->command==IOMEM_GET_CLOCK) snapshot_clock(io,now_us);
        ++io->commands;
        io->consumed = io->accepted = 0;
        io->active_since = io->byte_since = now_us;
        io->phase = IOMEM_WAIT_FREE;
        if (mouse_command(io->command)) {
            io->mouse_expected=(uint8_t)mouse_card_params(io->command-IOMEM_MOUSE_BASE);
            io->mouse_received=0;
            if (io->mouse_expected) io->phase=IOMEM_MOUSE_PARAMS;
            else execute_mouse(io);
        }
        return io->command == IOMEM_BOOT_DOWNLOAD ? IOMEM_BOOT_STARTED : IOMEM_NO_EVENT;

    case IOMEM_MOUSE_PARAMS:
        // SPI reads only consume a request advertised in its status snapshot.
        if (!frame(ctx,SPI_APL2CTRL,0,&reply)) return IOMEM_BAD_FRAME;
        if (reply.flags & SPI_FLAG_RESPONSE) return IOMEM_UNEXPECTED_PENDING;
        if (reply.flags & SPI_FLAG_REQUEST) {
            io->mouse_params[io->mouse_received++]=reply.data;
            io->byte_since=now_us;
            if (io->mouse_received==io->mouse_expected) execute_mouse(io);
        }
        return IOMEM_NO_EVENT;

    case IOMEM_WAIT_FREE:
    case IOMEM_WAIT_CONSUMED:
        if (!frame(ctx, SPI_POLL, 0, &reply))
            return IOMEM_BAD_FRAME;
        // Consecutive mouse calls can post a new request immediately after
        // consuming the last response, before we have polled its clear.
        // Accept that overlap only at a completed nonboot transaction.
        const bool next_request = io->phase==IOMEM_WAIT_CONSUMED &&
            io->command!=IOMEM_BOOT_DOWNLOAD && io->consumed+1==response_size(io) &&
            !(reply.flags & SPI_FLAG_RESPONSE);
        if ((reply.flags & SPI_FLAG_REQUEST) && !next_request)
            return IOMEM_UNEXPECTED_PENDING;
        if (reply.flags & SPI_FLAG_RESPONSE)
            return IOMEM_NO_EVENT;
        if (io->phase == IOMEM_WAIT_CONSUMED) {
            // Apple may have consumed the write before the first poll.
            const uint32_t latency = (uint32_t)(now_us - io->written_at);
            if (latency > io->max_latency_us)
                io->max_latency_us = latency;
            ++io->consumed;
            const uint32_t total = response_size(io);
            if (io->consumed == total) {
                // Leave a cooperative idle boundary even if the next
                // request is already pending, so USB/Ethernet can run.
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
        if (io->consumed) {
            const uint32_t index=io->consumed-1;
            if (io->command==IOMEM_GET_CLOCK && index<io->clock_length)
                data=io->clock_response[index];
            else if (mouse_command(io->command) && index<io->mouse_length)
                data=io->mouse_response[index];
            else if (io->command!=IOMEM_BOOT_DOWNLOAD ||
                !rom_download_byte(&io->image,io->image_available,index,&data))
                return IOMEM_BAD_STATE;
        }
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