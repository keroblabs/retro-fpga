#include "app.h"
#include "boot-download-v1.h"
#include "protocol.h"
#include "spi_bitbang.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); exit(EXIT_FAILURE); \
} } while (0)

typedef struct {
    spi_bitbang_t wire;
    // Wire time is tracked in ns; the firmware scheduler uses us.
    uint64_t now, cs_changed, sck_changed, mosi_changed;
    uint32_t minimum;
    bool cs, sck, mosi, sampling_failed, raw, request, response, key, auto_consume;
    unsigned preamble, selected, samples, closes, reads;
    int fail_at;
    uint16_t tx, last_tx, raw_rx;
    uint8_t flags, request_data;
    uint8_t replies[1 + ROM_RESPONSE_SIZE], key_data[KEYBOARD_CAPACITY];
    unsigned replies_count, key_count;
    uint8_t pads[64][2];
    unsigned pad_count, reset_count, akd_count;
    bool akd, mouse_irq;
    uint8_t vbl_count;
    unsigned irq_updates, debug_index, debug_snapshots;
    uint8_t debug_data[CPU_DEBUG_SIZE];
    uint8_t uart[128];
    unsigned uart_read, uart_write;
} fixture_t;

static void reset_fixture(fixture_t *f, uint32_t minimum)
{
    *f = (fixture_t){.cs = true, .minimum = minimum, .fail_at = -1};
}

static void commit(fixture_t *f)
{
    const uint8_t selector = (uint8_t)(f->tx >> 8), data = (uint8_t)f->tx;
    if (f->raw)
        return;
    switch (selector) {
    case SPI_APL2CTRL:
        ++f->reads;
        if (f->flags & SPI_FLAG_REQUEST)
            f->request = false;
        break;
    case SPI_CTRL2APL:
        CHECK(!f->response && f->replies_count < sizeof(f->replies));
        f->replies[f->replies_count++] = data;
        f->response = !f->auto_consume;
        break;
    case SPI_KEYBOARD:
        CHECK(!f->key && f->key_count < sizeof(f->key_data) && data < 0x80);
        f->key_data[f->key_count++] = data;
        f->key = true;
        break;
    case SPI_KEYBOARD_AKD:
        CHECK(data <= 1);
        f->akd = data != 0;
        ++f->akd_count;
        break;
    case SPI_MOUSE_IRQ:
        CHECK(data<=1);
        f->mouse_irq=data!=0; ++f->irq_updates;
        break;
    case SPI_VBL_COUNT:
        CHECK(data==0);
        break;
    case SPI_CPU_DEBUG_SNAPSHOT:
        CHECK(data==CPU_DEBUG_MAGIC);
        f->debug_index=0; ++f->debug_snapshots;
        break;
    case SPI_CPU_DEBUG_READ:
        CHECK(data==0 && f->debug_index<CPU_DEBUG_SIZE);
        ++f->debug_index;
        break;
    case SPI_CPU_RESET:
        CHECK(data == SPI_CPU_RESET_PULSE);
        ++f->reset_count;
        f->key = f->response = f->request = f->mouse_irq = false;
        break;
    case SPI_POLL:
        CHECK(data == 0);
        break;
    default:
        CHECK(selector <= SPI_BUTTONS && f->pad_count < sizeof(f->pads) / sizeof(f->pads[0]));
        f->pads[f->pad_count][0] = selector;
        f->pads[f->pad_count++][1] = data;
        break;
    }
}

static void drive(void *ctx, spi_pin_t pin, bool level)
{
    fixture_t *f = ctx;
    switch (pin) {
    case SPI_PIN_CS:
        if (f->cs == level)
            break;
        CHECK(!f->sck && f->now - f->sck_changed >= f->minimum);
        if (level) {
            CHECK(f->selected == 14 || f->sampling_failed);
            CHECK(f->now - f->sck_changed >= f->minimum && !f->mosi);
            f->preamble = 0;
            ++f->closes;
        } else {
            CHECK(f->preamble == 5 && !f->mosi);
            f->selected = f->samples = f->tx = 0;
            f->sampling_failed = false;
            f->flags = (f->request ? SPI_FLAG_REQUEST : 0) |
                       (f->response ? SPI_FLAG_RESPONSE : 0) | (f->key ? SPI_FLAG_KEY : 0);
        }
        f->cs = level;
        f->cs_changed = f->now;
        break;
    case SPI_PIN_SCK:
        if (f->sck == level)
            break;
        CHECK(f->now - f->sck_changed >= f->minimum);
        f->sck = level;
        f->sck_changed = f->now;
        if (!level)
            break;
        CHECK(f->now - f->cs_changed >= f->minimum);
        CHECK(f->now - f->mosi_changed >= f->minimum);
        if (f->cs) {
            CHECK(!f->mosi && ++f->preamble <= 5);
        } else if (++f->selected <= 13) {
            CHECK(f->samples == f->selected);
            f->tx = (uint16_t)((f->tx << 1) | (unsigned)f->mosi);
            if (f->selected == 13) {
                f->last_tx = f->tx;
                commit(f);
            }
        } else {
            CHECK(f->selected == 14 && f->samples == 13 && !f->mosi);
        }
        break;
    case SPI_PIN_MOSI:
        CHECK(!f->sck);
        f->mosi = level;
        f->mosi_changed = f->now;
        break;
    }
}

static bool sample(void *ctx, bool *level)
{
    fixture_t *f = ctx;
    CHECK(!f->cs && !f->sck && f->samples == f->selected && f->samples < 13);
    CHECK(f->now - f->mosi_changed == f->minimum / 2);
    if ((int)f->samples == f->fail_at) {
        f->sampling_failed = true;
        return false;
    }
    uint8_t data = SPI_UNUSED_REPLY;
    if (f->samples >= 5 && (f->tx >> (f->samples - 5)) == SPI_APL2CTRL &&
        (f->flags & SPI_FLAG_REQUEST))
        data = f->request_data;
    if (f->samples >= 5 && (f->tx >> (f->samples - 5)) == SPI_VBL_COUNT)
        data=f->vbl_count;
    if (f->samples >= 5 && (f->tx >> (f->samples - 5)) == SPI_CPU_DEBUG_READ)
        data=f->debug_data[f->debug_index];
    const uint16_t rx = f->raw ? f->raw_rx : (uint16_t)((f->flags << 8) | data);
    *level = ((rx >> (12 - f->samples++)) & 1u) != 0;
    return true;
}

static void delay(void *ctx, uint32_t ns)
{
    fixture_t *f = ctx;
    CHECK(ns >= f->minimum / 2);
    f->now += ns;
}

static spi_bus_t bus(fixture_t *f)
{
    static const spi_gpio_ops_t ops = {drive, sample, delay};
    f->wire = (spi_bitbang_t){&ops, f, f->minimum};
    return (spi_bus_t){spi_bitbang_exchange, &f->wire};
}

static bool uart_read(void *ctx, uint8_t *byte, uint8_t *errors)
{
    fixture_t *f = ctx;
    if (f->uart_read == f->uart_write)
        return false;
    *byte = f->uart[f->uart_read++];
    *errors = 0;
    return true;
}

static void input(fixture_t *f, const char *text)
{
    const size_t n = strlen(text);
    CHECK(n <= sizeof(f->uart) - f->uart_write);
    memcpy(f->uart + f->uart_write, text, n);
    f->uart_write += (unsigned)n;
}

static rom_image_t image(void)
{
    return (rom_image_t){boot_download_v1, BOOT_DOWNLOAD_V1_LENGTH,
                         BOOT_DOWNLOAD_V1_CRC32, BOOT_DOWNLOAD_V1_SOURCE_ID};
}

static void app_start(firmware_app_t *app, fixture_t *f, rom_image_t rom)
{
    reset_fixture(f, SPI_DEFAULT_HALF_PERIOD_NS);
    app_init(app, bus(f), rom, uart_read, f);
}

static void steps(firmware_app_t *app, fixture_t *f, unsigned n)
{
    for (unsigned i = 0; i < n; ++i) {
        const unsigned before = f->closes;
        app_step(app, f->now / 1000);
        CHECK(f->closes - before <= 1 && f->cs && !f->sck && !f->mosi);
    }
}

static void request(fixture_t *f, uint8_t opcode)
{
    CHECK(!f->request);
    f->request = true;
    f->request_data = opcode;
}

static void test_wire(void)
{
    fixture_t f;
    const uint8_t bytes[] = {0, 0xff, 0xa5, 0x5a};
    const uint32_t half_periods[] = {SPI_DEFAULT_HALF_PERIOD_NS, 2000, 5000};
    for (unsigned i = 0; i < sizeof(half_periods) / sizeof(*half_periods); ++i) {
        const uint32_t period = half_periods[i];
        reset_fixture(&f, period);
        f.raw = true;
        const spi_bus_t io = bus(&f);
        for (unsigned flags = 0; flags < 8; ++flags) {
            const uint8_t data = bytes[flags % 4];
            f.raw_rx = (uint16_t)((flags << 8) | data);
            spi_reply_t reply;
            const uint64_t start = f.now;
            CHECK(spi_frame(&io, SPI_POLL, bytes[(flags + 1) % 4], &reply));
            CHECK(reply.flags == flags && reply.data == data);
            CHECK(f.now - start == 42 * period);
            CHECK(f.cs && !f.sck && !f.mosi && f.now - f.cs_changed >= period);
            CHECK(f.last_tx == ((SPI_POLL << 8) | bytes[(flags + 1) % 4]));
        }
        spi_reply_t reply;
        f.raw_rx = 0x1fa5;
        CHECK(spi_frame(&io, 0x1f, 0x5a, &reply));
        CHECK(reply.flags == 0x1f && reply.data == 0xa5 && f.last_tx == 0x1f5a);
        f.fail_at = 9;
        CHECK(!spi_frame(&io, SPI_CTRL2APL, 0xa5, &reply));
        CHECK(f.cs && !f.sck && !f.mosi && f.selected == 9);
        f.wire.half_period_ns = SPI_DEFAULT_HALF_PERIOD_NS - 2;
        CHECK(!spi_frame(&io, SPI_POLL, 0, &reply));
        f.wire.half_period_ns = period;
        CHECK(!spi_frame(&io, 32, 0, &reply));
        CHECK(f.closes == 10);
    }
}

static void test_mailbox(void)
{
    firmware_app_t app;
    fixture_t f;
    app_start(&app, &f, image());
    f.raw = true;
    steps(&app, &f, 1); // constant low before configuration
    f.raw_rx = 0x1fff;
    steps(&app, &f, 1); // constant high is not a valid link either
    CHECK(app.diag.invalid_frames == 2 && app.diag.stage == APP_WAIT_BOOT);
    f.raw = false;
    f.now += UINT64_C(3600000000000); // idle has no timeout
    steps(&app, &f, 1);
    CHECK(f.reads == 0 && f.replies_count == 0);

    request(&f, 0x10);
    steps(&app, &f, 1);
    f.request = false; // no advertised byte on the selector-zero frame
    steps(&app, &f, 1);
    CHECK(f.reads == 1 && app.iomem.commands == 0 && f.replies_count == 0);
    const uint8_t unknown[] = {0xff, 0x00};
    for (unsigned i = 0; i < sizeof(unknown); ++i) {
        request(&f, unknown[i]);
        steps(&app, &f, 4);
        CHECK(f.replies_count == i + 1 && f.replies[i] == 0x55);
        CHECK(app.iomem.command == unknown[i] && app.iomem.accepted == 1 && !app.iomem.consumed);
        steps(&app, &f, 12);
        CHECK(f.replies_count == i + 1 && !app.iomem.consumed && f.response);
        f.response = false;
        steps(&app, &f, 2);
        CHECK(app.iomem.consumed == 1 && app.iomem.phase == IOMEM_IDLE);
    }
    CHECK(f.pad_count == 0 && app.diag.boot_attempts == 0);
}

static void finish_boot(firmware_app_t *app, fixture_t *f)
{
    f->auto_consume = true;
    request(f, IOMEM_BOOT_DOWNLOAD);
    steps(app, f, 7);
    CHECK(app->diag.stage == APP_DOWNLOADING && f->replies_count == 0);
    const uint8_t pads[][2] = {{3, 0x80}, {4, 0x80}, {6, 0x80}, {7, 0x80}, {8, 0}};
    CHECK(f->pad_count == 5 && memcmp(f->pads, pads, sizeof(pads)) == 0);
    for (unsigned i = 0; i < 2 * sizeof(f->replies) + 10 && app->diag.stage == APP_DOWNLOADING; ++i)
        steps(app, f, 1);
}

static void test_boot(void)
{
    const rom_image_t rom = image();
    CHECK(rom_download_validate(&rom));
    uint8_t b;
    CHECK(!rom_download_byte(&rom, true, ROM_RESPONSE_SIZE, &b));
    CHECK(!rom_download_byte(&rom, true, UINT32_MAX, &b));
    CHECK(!rom_download_byte(&rom, false, 3, &b));
    CHECK(!rom_download_validate(&(rom_image_t){rom.payload, rom.length - 1, rom.crc32, 0}));
    CHECK(!rom_download_validate(&(rom_image_t){rom.payload, rom.length, rom.crc32 ^ 1, 0}));

    firmware_app_t app;
    fixture_t f;
    app_start(&app, &f, rom);
    input(&f, "ignored\r\n");
    finish_boot(&app, &f);
        CHECK(app.diag.stage == APP_DOWNLOAD_COMPLETE &&
            app.diag.download_us > 1000000 && app.diag.download_us < 1500000);
    CHECK(app.diag.boot_bytes_consumed == sizeof(f.replies) && f.replies_count == sizeof(f.replies));
    CHECK(!memcmp(f.replies, "\x60\0\xe0\x13", 4));
    CHECK(!memcmp(f.replies + 4, rom.payload, rom.length));
    CHECK(app.iomem.max_latency_us > 0);
    steps(&app, &f, 2);
    CHECK(f.key_count == 0 && app.keyboard.suppressed == 9 && app.keyboard.count == 0);
    request(&f, 0x42);
    // Drop the recorded full transfer from the fixture, not the application.
    f.replies_count = 0;
    steps(&app, &f, 5);
    CHECK(f.replies_count == 1 && f.replies[0] == IOMEM_UNKNOWN);
    CHECK(app.diag.boot_bytes_consumed == sizeof(f.replies));
    request(&f, IOMEM_BOOT_DOWNLOAD);
    steps(&app, &f, 3);
    CHECK(app.diag.stage == APP_FAULT && app.diag.fault == APP_FAULT_RESTART);
    CHECK(f.replies_count == 1);

    app_start(&app, &f, (rom_image_t){0});
    finish_boot(&app, &f);
    CHECK(app.diag.stage == APP_FAULT && app.diag.fault == APP_FAULT_IMAGE);
    CHECK(f.replies_count == 4 && !memcmp(f.replies, "\x60\x01\0\0", 4));
}

static void test_faults(void)
{
    firmware_app_t app;
    fixture_t f;
    app_start(&app, &f, image());
    request(&f, IOMEM_BOOT_DOWNLOAD);
    steps(&app, &f, 9); // ACK written, consumption delayed
    CHECK(f.replies_count == 1 && f.response && app.iomem.consumed == 0);
    f.now = (app.iomem.byte_since + IOMEM_BYTE_TIMEOUT_US - 1000) * 1000;
    steps(&app, &f, 1);
    CHECK(app.diag.stage == APP_DOWNLOADING);
    f.now += 1000000;
    steps(&app, &f, 3);
    CHECK(app.diag.fault == APP_FAULT_BYTE_TIMEOUT && f.replies_count == 1);
    CHECK(app.diag.boot_bytes_consumed == 0 && app.iomem.accepted == 1);

    app_start(&app, &f, image());
    request(&f, IOMEM_BOOT_DOWNLOAD);
    steps(&app, &f, 8);
    f.fail_at = 11;
    steps(&app, &f, 3);
    CHECK(app.diag.fault == APP_FAULT_WIRE && f.replies_count == 0 && f.sampling_failed);
    CHECK(f.cs && !f.sck && !f.mosi);

    app_start(&app, &f, image());
    request(&f, IOMEM_BOOT_DOWNLOAD);
    steps(&app, &f, 9);
    f.response = false;
    request(&f, IOMEM_BOOT_DOWNLOAD);
    steps(&app, &f, 3);
    CHECK(app.diag.fault == APP_FAULT_PENDING && f.replies_count == 1 && f.request);

    app_start(&app, &f, image());
    f.auto_consume = true;
    request(&f, IOMEM_BOOT_DOWNLOAD);
    steps(&app, &f, 10);
    CHECK(f.replies[0] == IOMEM_ACK && app.diag.boot_bytes_consumed == 1);
    f.now = (app.iomem.active_since + IOMEM_BOOT_TIMEOUT_US) * 1000;
    app.iomem.byte_since = f.now / 1000 - 1; // isolate the total deadline
    steps(&app, &f, 3);
    CHECK(app.diag.fault == APP_FAULT_BOOT_TIMEOUT && f.replies_count == 1);
}

static void test_keyboard(void)
{
    keyboard_t kbd = {0};
    const uint8_t raw[] = "aAZ 19:?()+-,'\"\r\n\n\b\x7f\x03\xff\0X\x1b[19~z";
    for (unsigned i = 0; i + 1 < sizeof(raw); ++i)
        keyboard_input(&kbd, raw[i], 0, 1000u * i, true);
    keyboard_input(&kbd, 'X', KEYBOARD_UART_OVERRUN, 100000, true);
    keyboard_input(&kbd, 'X', KEYBOARD_UART_FRAMING, 101000, true);
    CHECK(kbd.errors == 2 && kbd.overruns == 1 && kbd.unsupported == 9);
    const uint8_t clean[] = "AAZ 19:?()+-,'\"\r\r\b\bZ";
    CHECK(kbd.count == sizeof(clean) - 1);
    for (unsigned i = 0; i + 1 < sizeof(clean); ++i) {
        CHECK(keyboard_poll(&kbd, false) && keyboard_front(&kbd) == clean[i]);
        kbd.in_flight = true;
        CHECK(!keyboard_poll(&kbd, true));
    }
    CHECK(!keyboard_poll(&kbd, false) && kbd.delivered == sizeof(clean) - 1);
    keyboard_input(&kbd, 0, 0, 200000, true);
    for (unsigned n = 0; n < KEYBOARD_CAPACITY + 2; ++n)
        keyboard_input(&kbd, (uint8_t)('0' + n % 10), 0, 230000, true);
    CHECK(kbd.high_water == KEYBOARD_CAPACITY && kbd.dropped == 2);
    for (unsigned n = 0; n < KEYBOARD_CAPACITY; ++n) {
        CHECK(keyboard_poll(&kbd, false) && keyboard_front(&kbd) == '0' + n % 10);
        kbd.in_flight = true;
    }
    CHECK(!keyboard_poll(&kbd, false) && kbd.count == 0);

    firmware_app_t app;
    fixture_t f;
    app_start(&app, &f, image());
    finish_boot(&app, &f);
    input(&f, "aab\r\n");
    steps(&app, &f, 2);
    CHECK(f.key && f.key_count == 1 && app.keyboard.delivered == 0);
    f.now += UINT64_C(10000) * IOMEM_BYTE_TIMEOUT_US;
    steps(&app, &f, 10);
    CHECK(f.key_count == 1 && app.diag.stage == APP_DOWNLOAD_COMPLETE);
    for (unsigned i = 0; i < 4; ++i) {
        f.key = false;
        steps(&app, &f, 2);
    }
    CHECK(f.key_count == 4 && !memcmp(f.key_data, "AAB\r", 4));
    CHECK(app.keyboard.delivered == 4 && app.keyboard.count == 0);
}

static void test_hid(void)
{
    hid_input_t h;
    keyboard_t kb = {0};
    hid_input_init(&h);
    uint8_t code;
    CHECK(h.caps_lock && !memcmp(h.paddle, "\x80\x80\x80\x80", 4));
    for (unsigned i = 0; i < 26; ++i) {
        CHECK(hid_apple_key(4 + i, 0, true, &code) && code == 'A' + i);
        CHECK(hid_apple_key(4 + i, 0, false, &code) && code == 'a' + i);
        CHECK(hid_apple_key(4 + i, 0x20, false, &code) && code == 'A' + i);
        CHECK(hid_apple_key(4 + i, 0x11, false, &code) && code == i + 1);
    }
    static const uint8_t usages[] = {0x1f,0x2d,0x2e,0x2f,0x30,0x31,0x32,0x33,0x34,0x35,0x36,0x37,0x38,0x64};
    const char *shifted = "\"_+{}~~:@~<>?|";
    for (unsigned i = 0; i < sizeof(usages); ++i)
        CHECK(hid_apple_key(usages[i], 2, true, &code) && code == shifted[i]);
    CHECK(hid_apple_key(0x64,0,true,&code) && code == '\\');
    CHECK(hid_apple_key(0x4f,0,true,&code) && code == 0x15);
    CHECK(hid_apple_key(0x50,0,true,&code) && code == 8);
    CHECK(hid_apple_key(0x51,0,true,&code) && code == 10);
    CHECK(hid_apple_key(0x52,0,true,&code) && code == 11);
    CHECK(hid_apple_key(0x29,0,true,&code) && code == 27);
    CHECK(hid_apple_key(0x2c,1,true,&code) && code == 0);
    CHECK(!hid_apple_key(0x3a,0,true,&code));
    const uint8_t a[6]={4}, caps[6]={0x39}, empty[6]={0}, j[6]={0x0d}, p[6]={0x13}, r[6]={0x15};
    hid_input_keyboard(&h,&kb,0,a,0,true);
    hid_input_keyboard(&h,&kb,0,a,1,true);
    CHECK(kb.count == 1 && keyboard_front(&kb) == 'A');
    CHECK(hid_input_any_key_down(&h));
    hid_input_tick(&h,&kb,HID_REPEAT_DELAY_US,true);
    CHECK(kb.count == 2);
    hid_input_keyboard(&h,&kb,0,empty,600000,true);
    hid_input_tick(&h,&kb,700000,true);
    CHECK(kb.count == 2 && !hid_input_any_key_down(&h));
    hid_input_keyboard(&h,&kb,0,caps,700001,true);
    hid_input_keyboard(&h,&kb,0,caps,700002,true);
    CHECK(!h.caps_lock && kb.count == 2 && !hid_input_any_key_down(&h));
    hid_input_keyboard(&h,&kb,0,empty,700003,true);
    hid_input_keyboard(&h,&kb,0,a,700004,true);
    CHECK(kb.count == 3 && kb.queue[2] == 'a');
    // Mouse reports remain independent of the four game-port axes/switches.
    hid_input_mouse(&h,1,-128,127,-1);
    CHECK(h.mouse_buttons == 1 && h.mouse_x == -128 && h.mouse_y == 127 && h.mouse_wheel == -1);
    CHECK(!memcmp(h.paddle, "\x80\x80\x80\x80", 4) && !hid_input_buttons(&h));
    // F310 descriptor: X,Y,Z,Rz; hat and buttons; two vendor bytes.
    const uint8_t raw[8] = {255,0,0,255,0xf8,0x01,0xaa,0x55};
    f310_report_t g;
    CHECK(f310_decode(raw,sizeof(raw),&g));
    CHECK(g.x == 255 && g.y == 0 && g.rx == 0 && g.ry == 255);
    CHECK(g.hat == 8 && g.buttons == 0x1f);
    CHECK(!f310_decode(raw,7,&g) && !f310_decode(raw,9,&g) && !f310_decode(NULL,8,&g));
    hid_input_gamepad(&h,&g);
    CHECK(!memcmp(h.paddle, "\x00\xff\xff\x00", 4) && hid_input_buttons(&h) == 1);
    hid_input_keyboard(&h,&kb,0x40,empty,700007,true);
    CHECK(hid_input_buttons(&h) == 3 && !hid_input_any_key_down(&h));
    hid_input_mouse_removed(&h);
    CHECK(!h.mouse_buttons && hid_input_buttons(&h) == 3);
    hid_input_gamepad_removed(&h);
    CHECK(hid_input_buttons(&h) == 2 && !memcmp(h.paddle, "\x80\x80\x80\x80", 4));
    g.buttons = 0x20; // RB, independent of keyboard Alt
    hid_input_gamepad(&h,&g);
    hid_input_keyboard_removed(&h);
    CHECK(hid_input_buttons(&h) == 2);
    hid_input_tick(&h,&kb,750010,true);
    CHECK(!memcmp(h.paddle, "\x00\xff\xff\x00", 4)); // no idle centering
    hid_input_keyboard(&h,&kb,8,j,750011,true);
    CHECK(!memcmp(h.paddle, "\x00\xff\xff\x00", 4) && kb.count == 3);
    hid_input_keyboard(&h,&kb,8,p,750012,true);
    CHECK(!memcmp(h.paddle, "\x00\xff\xff\x00", 4) && kb.count == 3);
    hid_input_gamepad_removed(&h);
    hid_input_keyboard(&h,&kb,12,r,750015,true);
    CHECK(h.reset == INPUT_RESET_COLD && kb.count == 3);

    firmware_app_t app;
    fixture_t f;
    app_start(&app,&f,image());
    finish_boot(&app,&f);
    hid_input_mouse(&app.hid,1,5,-5,0);
    g = (f310_report_t){.x=42,.y=255,.rx=0,.ry=123,.buttons=0x10};
    hid_input_gamepad(&app.hid,&g);
    hid_input_keyboard(&app.hid,&app.keyboard,0x40,a,f.now/1000,true);
    steps(&app,&f,14);
    CHECK(f.akd && f.akd_count == 1);
    CHECK(f.pad_count == 10 && f.key_count == 1 && f.key_data[0] == 'A');
    const uint8_t changed[][2] = {{SPI_PDL0,0},{SPI_PDL1,123},{SPI_PDL2,42},{SPI_PDL3,255},{SPI_BUTTONS,3}};
    CHECK(!memcmp(f.pads+5,changed,sizeof(changed)));
    // Mouse unplug has no game-port effect. Gamepad release must not
    // release keyboard Alt, even while the Apple strobe is pending.
    hid_input_mouse_removed(&app.hid);
    hid_input_gamepad_removed(&app.hid);
    steps(&app,&f,12);
    const uint8_t neutral[][2] = {{SPI_PDL0,128},{SPI_PDL1,128},{SPI_PDL2,128},{SPI_PDL3,128},{SPI_BUTTONS,2}};
    CHECK(f.pad_count == 15 && !memcmp(f.pads+10,neutral,sizeof(neutral)));
    hid_input_keyboard_removed(&app.hid);
    steps(&app,&f,4);
    CHECK(f.pads[15][0] == SPI_BUTTONS && f.pads[15][1] == 0);
    CHECK(!f.akd && f.akd_count == 2 && f.key);
    hid_input_keyboard(&app.hid,&app.keyboard,12,r,f.now/1000,true);
    hid_input_keyboard(&app.hid,&app.keyboard,0,empty,f.now/1000,true);
    steps(&app,&f,6);
    CHECK(f.reset_count == 1 && app.reset_until && app.cold_until && !app.keyboard.count);
    CHECK(f.pads[16][0] == SPI_BUTTONS && f.pads[16][1] == 1);
    f.now = (app.cold_until + 1) * 1000;
    steps(&app,&f,4);
    CHECK(f.pads[17][0] == SPI_BUTTONS && f.pads[17][1] == 0);
    hid_input_keyboard(&app.hid,&app.keyboard,8,r,f.now/1000,true);
    steps(&app,&f,4);
    CHECK(f.reset_count == 2 && app.diag.stage == APP_DOWNLOAD_COMPLETE);
}

static void test_akd(void)
{
    firmware_app_t app;
    fixture_t f;
    const uint8_t up[6]={0x52}, both[6]={0x52,0x51}, down[6]={0x51};
    const uint8_t empty[6]={0}, rollover[6]={1}, unsupported[6]={0x3a};
    app_start(&app,&f,image());
    finish_boot(&app,&f);
    CHECK(!f.akd && !f.akd_count);
    hid_input_keyboard(&app.hid,&app.keyboard,0,up,f.now/1000,true);
    steps(&app,&f,2);
    CHECK(f.akd && !f.key); // Publish key-down before queued keycode.
    steps(&app,&f,2);
    CHECK(f.akd && f.key && f.key_data[0] == 0x0b && f.key_count == 1);
    hid_input_keyboard(&app.hid,&app.keyboard,0,rollover,f.now/1000,true);
    CHECK(hid_input_any_key_down(&app.hid)); // Malformed HID report is not release.
    hid_input_keyboard(&app.hid,&app.keyboard,0,both,f.now/1000,true);
    hid_input_keyboard(&app.hid,&app.keyboard,0,down,f.now/1000,true);
    steps(&app,&f,4);
    CHECK(f.akd && f.akd_count == 1 && f.key_count == 1);
    hid_input_keyboard(&app.hid,&app.keyboard,0,empty,f.now/1000,true);
    steps(&app,&f,2);
    CHECK(!f.akd && f.akd_count == 2 && f.key); // Release bypasses busy mailbox.
    f.now += UINT64_C(1000000) * 1000;
    steps(&app,&f,4);
    CHECK(app.keyboard.count == 2 && f.key_count == 1); // No repeat after release.
    f.key = false;
    steps(&app,&f,2);
    CHECK(f.key_count == 2 && f.key_data[1] == 0x0a && !f.akd);
    f.key = false;
    steps(&app,&f,2);
    hid_input_keyboard(&app.hid,&app.keyboard,0,unsupported,f.now/1000,true);
    steps(&app,&f,4);
    CHECK(!f.akd && f.akd_count == 2);
    hid_input_keyboard(&app.hid,&app.keyboard,0,up,f.now/1000,true);
    steps(&app,&f,4);
    CHECK(f.akd && f.key);
    hid_input_keyboard_removed(&app.hid);
    steps(&app,&f,2);
    CHECK(!f.akd && f.akd_count == 4 && f.key);
}

static void test_remote_reset(void)
{
    firmware_app_t app;
    fixture_t f;
    app_start(&app,&f,image());
    CHECK(!app_request_cpu_reset(&app,0)); // boot not finished
    finish_boot(&app,&f);
    const unsigned pads=f.pad_count;
    const unsigned boots=app.diag.boot_attempts;
    // A pending keyboard byte must not block reset; do not inject buttons.
    f.key=true;
    CHECK(app_request_cpu_reset(&app,f.now/1000));
    CHECK(!app_request_cpu_reset(&app,f.now/1000));
    steps(&app,&f,4);
    CHECK(f.reset_count==1 && app.remote_reset==APP_REMOTE_RESET_GUARD);
    CHECK(f.pad_count==pads && !f.key && !app.keyboard.count);
    f.now=(app.reset_until+1)*1000;
    steps(&app,&f,4);
    CHECK(app.remote_reset==APP_REMOTE_RESET_DONE);
    CHECK(app.diag.stage==APP_DOWNLOAD_COMPLETE && app.diag.boot_attempts==boots);
    CHECK(!app.cold_until && f.reset_count==1);

    // SW0/SW1 physical buttons, including gamepad, must not affect remote reset.
    app.hid.gamepad_buttons=1;
    CHECK(!app_request_cpu_reset(&app,f.now/1000));
    app.hid.gamepad_buttons=0;
    app.hid.modifiers=HID_ALT_RIGHT;
    CHECK(!app_request_cpu_reset(&app,f.now/1000));
    app.hid.modifiers=0;
    CHECK(app_request_cpu_reset(&app,f.now/1000));
    app.hid.modifiers=HID_ALT_LEFT; // arrives between request and service
    steps(&app,&f,4);
    CHECK(app.remote_reset==APP_REMOTE_RESET_FAILED && f.reset_count==1);
    app.hid.modifiers=0;
    steps(&app,&f,4);
    // If the mailbox cannot become idle before the deadline, fail safely.
    CHECK(app_request_cpu_reset(&app,f.now/1000));
    app.input_slot_free=false;
    app.iomem.phase=IOMEM_RECEIVE;
    f.now=(app.remote_reset_deadline+1)*1000;
    steps(&app,&f,1);
    CHECK(app.remote_reset==APP_REMOTE_RESET_FAILED && f.reset_count==1);
    app.iomem.phase=IOMEM_IDLE;
    CHECK(app_request_cpu_reset(&app,f.now/1000));
    steps(&app,&f,4);
    CHECK(f.reset_count==2 && app.remote_reset==APP_REMOTE_RESET_GUARD);
    // Even if the pulse was issued, a dead IOMEM link must not report success.
    f.fail_at=11;
    f.now=(app.reset_until+1)*1000;
    steps(&app,&f,1);
    CHECK(app.remote_reset==APP_REMOTE_RESET_FAILED && app.diag.stage==APP_FAULT);
    CHECK(!app_request_cpu_reset(&app,f.now/1000));
}

static bool clock_valid;
static uint64_t clock_value;
static unsigned clock_reads;
static bool clock_source(uint64_t now, uint64_t *utc)
{
    (void)now;
    ++clock_reads;
    *utc=clock_value;
    return clock_valid;
}

static void test_clock(void)
{
    firmware_app_t app;
    fixture_t f;
    app_start(&app,&f,image());
    iomem_set_clock_source(&app.iomem,clock_source);
    finish_boot(&app,&f);
    CHECK(app.diag.stage==APP_DOWNLOAD_COMPLETE);
    const unsigned boot_count=app.diag.boot_bytes_consumed;
    f.replies_count=0;
    clock_valid=false; clock_reads=0;
    request(&f,IOMEM_GET_CLOCK);
    steps(&app,&f,20);
    CHECK(f.replies_count==2 && f.replies[0]==IOMEM_ACK && f.replies[1]==0);
    CHECK(app.iomem.phase==IOMEM_IDLE && clock_reads==1 && app.diag.boot_attempts==1);
    clock_valid=true; clock_value=UINT64_C(1797710109000000);
    f.replies_count=0; f.auto_consume=false;
    request(&f,IOMEM_GET_CLOCK);
    steps(&app,&f,10);
    CHECK(f.replies_count==1 && f.response && f.replies[0]==IOMEM_ACK);
    // Stall the ACK and change the time source: response must be one snapshot.
    clock_value+=UINT64_C(86400000000);
    steps(&app,&f,15);
    CHECK(f.replies_count==1 && clock_reads==2);
    f.response=false; f.auto_consume=true;
    steps(&app,&f,100);
    CHECK(f.replies_count==1+CLOCK_RESPONSE_SIZE && app.iomem.phase==IOMEM_IDLE);
    const char expected[]="12,06,19,19,55,09";
    for (unsigned j=0;j<CLOCK_TEXT_LENGTH;j++)
        CHECK(f.replies[j+1]==((uint8_t)expected[j]|0x80u));
    CHECK(f.replies[CLOCK_RESPONSE_SIZE]==0 && clock_reads==2);
    CHECK(app.diag.stage==APP_DOWNLOAD_COMPLETE && app.diag.boot_bytes_consumed==boot_count);
    f.replies_count=0;
    request(&f,IOMEM_GET_CLOCK);
    steps(&app,&f,100);
    const char tomorrow[]="12,00,20,19,55,09";
    for (unsigned j=0;j<CLOCK_TEXT_LENGTH;j++)
        CHECK(f.replies[j+1]==((uint8_t)tomorrow[j]|0x80u));
    CHECK(f.replies[CLOCK_RESPONSE_SIZE]==0 && clock_reads==3);
    // Reset path remains operational after a complete clock transaction.
    CHECK(app_request_cpu_reset(&app,f.now/1000));
    steps(&app,&f,4);
    CHECK(f.reset_count==1);
}

static void mouse_call(firmware_app_t *app, fixture_t *f, uint8_t cmd,
                       const uint8_t *params, unsigned n, unsigned count)
{
    f->replies_count=0;
    request(f,IOMEM_MOUSE_BASE+cmd);
    for (unsigned i=0; i<n; ++i) {
        for (unsigned j=0; f->request && j<20; ++j) steps(app,f,1);
        CHECK(!f->request);
        request(f,params[i]);
    }
    for (unsigned j=0; f->replies_count<count+1 && j<100; ++j) steps(app,f,1);
    CHECK(f->replies_count==count+1 && f->replies[0]==IOMEM_ACK);
    CHECK(app->diag.stage==APP_DOWNLOAD_COMPLETE);
    // Do not poll consumption of the last byte yet. The next call can post
    // immediately and exercise the WAIT_CONSUMED/next-request overlap.
}

static void test_mouse(void)
{
    firmware_app_t app;
    fixture_t f;
    app_start(&app,&f,image());
    finish_boot(&app,&f);
    CHECK(app.diag.stage==APP_DOWNLOAD_COMPLETE);
    const uint8_t enable[]={MOUSE_ON|MOUSE_IRQ_MOVE|MOUSE_IRQ_BUTTON};
    mouse_call(&app,&f,MOUSE_INIT,NULL,0,0);
    mouse_call(&app,&f,MOUSE_SET,enable,1,0);
    // Reversed and nonzero bounds on X, separate unsigned Y bounds.
    const uint8_t clamp_x[]={200,10,0,0,0}, clamp_y[]={5,100,0,0,1};
    mouse_call(&app,&f,MOUSE_CLAMP,clamp_x,5,0);
    mouse_call(&app,&f,MOUSE_CLAMP,clamp_y,5,0);
    CHECK(app.iomem.mouse.x==10 && app.iomem.mouse.y==5);
    hid_input_mouse(&app.hid,1,25,20,0);
    hid_input_mouse(&app.hid,1,20,10,0);
    steps(&app,&f,10);
    CHECK(f.mouse_irq && app.iomem.mouse.x==55 && app.iomem.mouse.y==35);
    // Clock and mouse share the same transport; a pending mouse cause
    // must survive a clock request and the next immediately posted SERVE.
    f.replies_count=0;
    request(&f,IOMEM_GET_CLOCK);
    for (unsigned j=0; f.replies_count<2 && j<100; ++j) steps(&app,&f,1);
    CHECK(f.replies_count==2 && f.replies[0]==IOMEM_ACK && f.replies[1]==0 && f.mouse_irq);
    CHECK(!memcmp(app.hid.paddle,"\x80\x80\x80\x80",4));
    mouse_call(&app,&f,MOUSE_SERVE,NULL,0,1);
    CHECK(f.replies[1]==(MOUSE_IRQ_MOVE|MOUSE_IRQ_BUTTON) && !f.mouse_irq);
    mouse_call(&app,&f,MOUSE_READ,NULL,0,5);
    CHECK(!memcmp(f.replies+1,(uint8_t[]){55,35,0,0,MOUSE_MOVED|MOUSE_BUTTON},5));
    mouse_call(&app,&f,MOUSE_READ,NULL,0,5);
    CHECK(f.replies[5]==(MOUSE_BUTTON|MOUSE_PREV_BUTTON));
    hid_input_mouse_removed(&app.hid);
    hid_input_mouse(&app.hid,2,-128,127,0); // right button ignored, signed clipping
    steps(&app,&f,10);
    CHECK(f.mouse_irq && app.iomem.mouse.x==10 && app.iomem.mouse.y==100);
    mouse_call(&app,&f,MOUSE_SERVE,NULL,0,1);
    CHECK(f.replies[1]==(MOUSE_IRQ_MOVE|MOUSE_IRQ_BUTTON));
    mouse_call(&app,&f,MOUSE_READ,NULL,0,5);
    CHECK(f.replies[5]==(MOUSE_MOVED|MOUSE_PREV_BUTTON));
    const uint8_t pos[]={255,0,255,0};
    mouse_call(&app,&f,MOUSE_POS,pos,4,4);
    CHECK(!memcmp(f.replies+1,(uint8_t[]){200,5,0,0},4));
    mouse_call(&app,&f,MOUSE_HOME,NULL,0,0);
    CHECK(app.iomem.mouse.x==10 && app.iomem.mouse.y==5);
    mouse_call(&app,&f,MOUSE_CLEAR,NULL,0,0);
    CHECK(app.iomem.mouse.x==10 && app.iomem.mouse.y==5);
    const uint8_t vbl[]={MOUSE_ON|MOUSE_IRQ_VBL};
    mouse_call(&app,&f,MOUSE_SET,vbl,1,0);
    steps(&app,&f,100);
    CHECK(!f.mouse_irq && app.iomem.vbl_valid);
    ++f.vbl_count;
    steps(&app,&f,100);
    CHECK(f.mouse_irq && app.iomem.mouse_vbl_edges==1);
    app.iomem.mouse_irq_inhibit=true;
    steps(&app,&f,10);
    CHECK(!f.mouse_irq && app.iomem.mouse.irq==MOUSE_IRQ_VBL);
    app.iomem.mouse_irq_inhibit=false;
    steps(&app,&f,10);
    CHECK(f.mouse_irq);
    mouse_call(&app,&f,MOUSE_SERVE,NULL,0,1);
    CHECK(f.replies[1]==MOUSE_IRQ_VBL && !f.mouse_irq);
    CHECK(app.iomem.last_mouse_serve==MOUSE_IRQ_VBL && app.iomem.mouse_calls[MOUSE_SERVE]==3);
    steps(&app,&f,100);
    CHECK(!f.mouse_irq);
    f.vbl_count+=2; // missed frames coalesce to one pending VBL cause
    steps(&app,&f,100);
    CHECK(f.mouse_irq && app.iomem.mouse_vbl_edges==3);
    // Single service preserves the first IRQ trace even when a subsequent
    // VBL cause becomes pending before the foreground recovers.
    app.iomem.mouse_irq_once=true;
    const unsigned asserts=app.iomem.mouse_irq_asserts;
    mouse_call(&app,&f,MOUSE_SERVE,NULL,0,1);
    CHECK(!f.mouse_irq && app.iomem.mouse_irq_inhibit && !app.iomem.mouse_irq_once);
    ++f.vbl_count;
    steps(&app,&f,100);
    CHECK(!f.mouse_irq && app.iomem.mouse.irq==MOUSE_IRQ_VBL);
    CHECK(app.iomem.mouse_irq_asserts==asserts);
    app.iomem.mouse_irq_inhibit=false;
    steps(&app,&f,100);
    CHECK(f.mouse_irq);
    const uint8_t off[]={0};
    mouse_call(&app,&f,MOUSE_SET,off,1,0);
    CHECK(!f.mouse_irq && app.iomem.mouse.mode==0);
    mouse_call(&app,&f,MOUSE_COUT,(uint8_t[]){1},1,0);
    mouse_call(&app,&f,MOUSE_CIN,NULL,0,1);
    CHECK(f.replies[1]=='0');
    mouse_call(&app,&f,MOUSE_CIN,NULL,0,1);
    CHECK(f.replies[1]==',');
    mouse_call(&app,&f,MOUSE_SET,enable,1,0);
    hid_input_mouse(&app.hid,1,1,1,0);
    steps(&app,&f,20);
    CHECK(f.mouse_irq);
    CHECK(app_request_cpu_reset(&app,f.now/1000));
    steps(&app,&f,10);
    CHECK(f.reset_count==1 && !f.mouse_irq && !app.iomem.mouse.mode);
    // Incomplete parameters must not execute or grow the fixed buffer.
    app_start(&app,&f,image());
    finish_boot(&app,&f);
    request(&f,IOMEM_MOUSE_BASE+MOUSE_CLAMP);
    steps(&app,&f,5);
    CHECK(app.iomem.phase==IOMEM_MOUSE_PARAMS && !f.request);
    request(&f,10); steps(&app,&f,5);
    CHECK(app.iomem.mouse_received==1 && app.iomem.mouse.min_x==0);
    f.now+=(uint64_t)IOMEM_BYTE_TIMEOUT_US*1000u;
    steps(&app,&f,1);
    CHECK(app.diag.stage==APP_FAULT && app.diag.fault==APP_FAULT_BYTE_TIMEOUT);
}

static void test_cpu_debug(void)
{
    firmware_app_t app;
    fixture_t f;
    app_start(&app,&f,image());
    CHECK(!app_request_cpu_debug(&app,f.now/1000));
    finish_boot(&app,&f);
    for (unsigned i=0;i<CPU_DEBUG_SIZE;++i) f.debug_data[i]=(uint8_t)i;
    f.debug_data[0]=CPU_DEBUG_SIGNATURE;
    CHECK(app_request_cpu_debug(&app,f.now/1000));
    CHECK(!app_request_cpu_debug(&app,f.now/1000));
    steps(&app,&f,5);
    f.replies_count=0;
    request(&f,IOMEM_GET_CLOCK);
    for (unsigned n=0;n<10000 && app.cpu_debug==APP_CPU_DEBUG_PENDING;++n)
        steps(&app,&f,1);
    CHECK(app.cpu_debug==APP_CPU_DEBUG_DONE && app.cpu_debug_count==CPU_DEBUG_SIZE);
    CHECK(f.debug_snapshots==1 && f.debug_index==CPU_DEBUG_SIZE);
    CHECK(!memcmp(f.debug_data,app.cpu_debug_data,CPU_DEBUG_SIZE));
    CHECK(f.replies_count==2 && f.replies[0]==IOMEM_ACK);
    CHECK(app.diag.stage==APP_DOWNLOAD_COMPLETE);
    // Older FPGA returns FF rather than a valid snapshot signature.
    f.debug_data[0]=0xff;
    CHECK(app_request_cpu_debug(&app,f.now/1000));
    steps(&app,&f,20);
    CHECK(app.cpu_debug==APP_CPU_DEBUG_FAILED && app.diag.stage==APP_DOWNLOAD_COMPLETE);
    CHECK(app_request_cpu_debug(&app,f.now/1000));
    f.now+=UINT64_C(5000001000);
    steps(&app,&f,1);
    CHECK(app.cpu_debug==APP_CPU_DEBUG_FAILED && app.diag.stage==APP_DOWNLOAD_COMPLETE);
}

int main(int argc, char **argv)
{
    static const struct { const char *name; void (*test)(void); } tests[] = {
        {"wire", test_wire}, {"mailbox", test_mailbox}, {"boot", test_boot},
        {"faults", test_faults}, {"keyboard", test_keyboard}, {"hid", test_hid}, {"akd", test_akd}, {"remote_reset", test_remote_reset}, {"clock", test_clock}, {"mouse", test_mouse}, {"cpu_debug", test_cpu_debug},
    };
    CHECK(argc == 2);
    const bool all = strcmp(argv[1], "all") == 0;
    bool matched = false;
    for (unsigned n = 0; n < sizeof(tests) / sizeof(tests[0]); ++n)
        if (all || strcmp(argv[1], tests[n].name) == 0) {
            tests[n].test();
            matched = true;
        }
    CHECK(matched);
    return EXIT_SUCCESS;
}