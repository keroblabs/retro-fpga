#include <stdlib.h>
#define RETRO_USB_HOST_INTEGRATED 1
#define RETRO_USB_HOST_NATIVE_TEST 1
#include "../source/usb_host/keyboard_host.c"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); exit(EXIT_FAILURE); \
} } while (0)

static const uint8_t f310_desc[] = {
    0x05,0x01,0x09,0x04,0xa1,0x01,0xa1,0x02,0x75,0x08,0x95,0x04,0x15,0x00,0x26,0xff,
    0x00,0x35,0x00,0x46,0xff,0x00,0x09,0x30,0x09,0x31,0x09,0x32,0x09,0x35,0x81,0x02,
    0x75,0x04,0x95,0x01,0x25,0x07,0x46,0x3b,0x01,0x65,0x14,0x09,0x39,0x81,0x42,0x65,
    0x00,0x75,0x01,0x95,0x0c,0x25,0x01,0x45,0x01,0x05,0x09,0x19,0x01,0x29,0x0c,0x81,
    0x02,0x06,0x00,0xff,0x75,0x01,0x95,0x10,0x25,0x01,0x45,0x01,0x09,0x01,0x81,0x02,
    0xc0,0xa1,0x02,0x75,0x08,0x95,0x07,0x46,0xff,0x00,0x26,0xff,0x00,0x09,0x02,0x91,
    0x02,0xc0,0xc0
};

static void mount(uint8_t dev, uint8_t instance, uint8_t proto)
{
    protocol[dev][instance] = proto;
    tuh_hid_mount_cb(dev, instance, NULL, 0);
}

int main(void)
{
    firmware_app_t app;
    app_init(&app,(spi_bus_t){0},(rom_image_t){0},NULL,NULL);
    app.diag.stage = APP_DOWNLOAD_COMPLETE;
    mouse_card_execute(&app.iomem.mouse,MOUSE_SET,
                       (uint8_t[]){MOUSE_ON|MOUSE_IRQ_MOVE|MOUSE_IRQ_BUTTON},NULL);
    usb_host_start(&app);
    CHECK(CFG_TUH_HUB == 1 && CFG_TUH_DEVICE_MAX >= 3 && CFG_TUH_HID >= 4);
    CHECK(sizeof(f310_desc) == 99 && f310_descriptor_matches(f310_desc,sizeof(f310_desc)));
    CHECK(!f310_descriptor_matches(f310_desc,98) && !f310_descriptor_matches(NULL,99));
    uint8_t different[99]; memcpy(different,f310_desc,sizeof(different)); different[22] ^= 1;
    CHECK(!f310_descriptor_matches(different,sizeof(different)));

    root_connected = true;
    tuh_event_hook_cb(0,HCD_EVENT_DEVICE_ATTACH,true);
    usb_host_task();
    CHECK(usb_host_diag.stage == USB_ENUMERATING);
    // Enumeration order deliberately different from the physical device roles.
    mount(2,0,HID_ITF_PROTOCOL_MOUSE); // standalone mouse first
    CHECK(!polls[2][0]);  // no interrupt poll before device configured
    tuh_mount_cb(2);
    CHECK(polls[2][0] == 1);
    // A composite receiver: its mouse is independent of the standalone one.
    mount(1,0,HID_ITF_PROTOCOL_MOUSE);
    mount(1,1,HID_ITF_PROTOCOL_KEYBOARD);
    CHECK(!polls[1][0] && !polls[1][1]);
    fail_poll[1][0] = true;
    tuh_mount_cb(1);
    CHECK(polls[1][0] == 1 && polls[1][1] == 1 && usb_host_diag.poll_failures == 1);
    fail_poll[1][0] = false;
    mock_us += 11000;
    usb_host_task();
    CHECK(polls[1][0] == 2 && usb_host_diag.poll_recoveries == 1);
    CHECK(polls[1][1] == 1 && polls[2][0] == 1);
    // A protocol-none HID is not automatically interpreted as a gamepad.
    vids[3] = F310_VID; pids[3] = F310_PID;
    tuh_hid_mount_cb(3,0,different,sizeof(different));
    CHECK(!slot_find(3,0));
    tuh_hid_mount_cb(3,0,f310_desc,sizeof(f310_desc));
    // One private DATA0 probe (initial DATA1 mismatch), then normal HID.
    test_usb.int_ep_ctrl = 0x3eu;
    test_usb.dev_addr_ctrl = 3u;
    test_usb.sie_ctrl = USB_SIE_CTRL_SOF_EN_BITS | USB_SIE_CTRL_KEEP_ALIVE_EN_BITS |
                       USB_SIE_CTRL_PULLDOWN_EN_BITS | USB_SIE_CTRL_EP0_INT_1BUF_BITS |
                       USB_SIE_CTRL_SEND_DATA_BITS;
    const uint32_t sie_base = test_usb.sie_ctrl & ~USB_SIE_CTRL_SEND_DATA_BITS;
    test_dpram.epx_ctrl = 0xa0000180u;
    test_dpram.epx_buf_ctrl = 0x6000u;
    tuh_mount_cb(3);
    CHECK(usb_host_diag.f310_probes == 1 && usb_host_diag.f310_probe_failures == 0);
    CHECK(epx_transactions == 1 && epx_pid[0] == USB_BUF_CTRL_DATA0_PID &&
          epx_addr[0] == (3u | (1u << USB_ADDR_ENDP_ENDPOINT_LSB)));
    CHECK(!epx_unsafe && usb_irq_enabled && test_usb.int_ep_ctrl == 0x3eu);
    CHECK(test_usb.dev_addr_ctrl == 3u && test_usb.sie_ctrl == sie_base &&
          test_dpram.epx_ctrl == 0xa0000180u && test_dpram.epx_buf_ctrl == 0x6000u);
    CHECK(!(test_usb.sie_status & USB_SIE_STATUS_DATA_SEQ_ERROR_BITS) && !test_usb.buf_status);
    CHECK(polls[3][0] == 1 && usb_host_diag.active_devices == 3);
    // Duplicate device callback cannot consume another private report.
    tuh_mount_cb(3);
    CHECK(epx_transactions == 1 && polls[3][0] == 1);
    CHECK(usb_host_diag.active_keyboards == 1 && usb_host_diag.active_mice == 2 &&
          usb_host_diag.active_gamepads == 1);

    const uint8_t kbd[8] = {HID_ALT_LEFT,0,4}, up[8] = {0};
    uint8_t pad[8] = {0,255,128,42,8,2,0xaa,0x55}; // RB, right X=128/Y=42
    const uint8_t m1[] = {1,5,0xff,1}, m2[] = {2,0xfe,8};
    tuh_hid_report_received_cb(1,1,kbd,sizeof(kbd));
    tuh_hid_report_received_cb(3,0,pad,sizeof(pad));
    tuh_hid_report_received_cb(1,0,m1,sizeof(m1));
    tuh_hid_report_received_cb(2,0,m2,sizeof(m2));
    CHECK(app.keyboard.count == 1 && hid_input_any_key_down(&app.hid));
    CHECK(hid_input_buttons(&app.hid) == 3 && app.hid.mouse_buttons == 3);
    CHECK(app.hid.mouse_x == -2 && app.hid.mouse_y == 8 && !app.hid.mouse_wheel);
    CHECK(app.iomem.mouse.x==3 && app.iomem.mouse.y==8 && app.iomem.mouse.button);
    CHECK(app.iomem.mouse.irq==(MOUSE_IRQ_MOVE|MOUSE_IRQ_BUTTON));
    CHECK(!memcmp(app.hid.paddle,"\x80\x2a\x00\xff",4));
    CHECK(usb_host_diag.gamepad_reports == 1 && usb_host_diag.mouse_reports == 2);
    CHECK(usb_host_diag.gamepad_axes[1] == 42 && usb_host_diag.gamepad_buttons == 32);
    pad[2] = 255;
    tuh_hid_report_received_cb(3,0,pad,7); // ignore malformed reports, rearm
    CHECK(app.hid.paddle[0] == 128 && usb_host_diag.bad_lengths == 1 && polls[3][0] == 3);
    tuh_hid_report_received_cb(3,0,pad,8);
    CHECK(app.hid.paddle[0] == 255);
    // A second keyboard shares Alt ownership and A must not be queued twice.
    mount(4,0,HID_ITF_PROTOCOL_KEYBOARD); tuh_mount_cb(4);
    tuh_hid_report_received_cb(4,0,kbd,sizeof(kbd));
    CHECK(app.keyboard.count == 1);
    tuh_event_hook_cb(0,HCD_EVENT_DEVICE_REMOVE,true);
    tuh_umount_cb(1); // device-before-interface callbacks as in TinyUSB 0.18
    tuh_hid_umount_cb(1,0); tuh_hid_umount_cb(1,1);
    CHECK(hid_input_any_key_down(&app.hid) && hid_input_buttons(&app.hid) == 3);
    CHECK(app.hid.mouse_buttons == 2 && app.hid.paddle[0] == 255);
    CHECK(!app.iomem.mouse.button && app.iomem.mouse.x==3 && app.iomem.mouse.y==8);
    usb_host_task();
    CHECK(usb_host_diag.attached && usb_host_diag.stage == USB_REPORT_RECEIVED);
    tuh_hid_report_received_cb(4,0,up,sizeof(up));
    CHECK(!hid_input_any_key_down(&app.hid) && hid_input_buttons(&app.hid) == 2);
    // Reconnect receiver/address reuse, including independent interface removal.
    mount(1,0,HID_ITF_PROTOCOL_MOUSE); mount(1,1,HID_ITF_PROTOCOL_KEYBOARD);
    tuh_mount_cb(1);
    tuh_hid_report_received_cb(1,1,kbd,sizeof(kbd));
    CHECK(app.keyboard.count == 2 && hid_input_buttons(&app.hid) == 3);
    tuh_hid_umount_cb(1,0);
    CHECK(app.hid.mouse_buttons == 2 && hid_input_any_key_down(&app.hid));
    // Gamepad-only disconnect must preserve keyboard state and mouse buttons.
    tuh_umount_cb(3); tuh_hid_umount_cb(3,0);
    CHECK(!memcmp(app.hid.paddle,"\x80\x80\x80\x80",4));
    CHECK(hid_input_buttons(&app.hid) == 1 && hid_input_any_key_down(&app.hid));
    CHECK(usb_host_diag.gamepad_dev == 0 && app.hid.mouse_buttons == 2);
    // Reconnect at the same address; tolerate an already-synchronised device
    // by consuming a valid DATA0 and a valid DATA1 before first normal IN.
    epx_index = 0;
    epx_results[0] = epx_results[1] = EPX_DATA;
    tuh_hid_mount_cb(3,0,f310_desc,sizeof(f310_desc));
    tuh_mount_cb(3);
    CHECK(usb_host_diag.f310_probes == 2 && !usb_host_diag.f310_probe_failures);
    CHECK(epx_transactions == 3 && epx_pid[0] == USB_BUF_CTRL_DATA0_PID &&
          epx_pid[1] == USB_BUF_CTRL_DATA1_PID);
    CHECK(usb_irq_enabled && !epx_unsafe && test_usb.int_ep_ctrl == 0x3eu);
    // A timeout after DATA0 was consumed must not queue a DATA0 poll when
    // the device may be expecting DATA1; other HID ownership is unaffected.
    tuh_umount_cb(3);
    epx_index = 0;
    epx_results[1] = EPX_TIMEOUT;
    unsigned saved_poll = polls[3][0];
    tuh_hid_mount_cb(3,0,f310_desc,sizeof(f310_desc));
    uint64_t before = mock_us;
    tuh_mount_cb(3);
    CHECK(usb_host_diag.f310_probes == 3 && usb_host_diag.f310_probe_failures == 1);
    CHECK(mock_us - before >= 50000u && mock_us - before < 110000u);
    CHECK(polls[3][0] == saved_poll && usb_irq_enabled && !epx_running);
    CHECK(!memcmp(app.hid.paddle,"\x80\x80\x80\x80",4));
    CHECK(hid_input_buttons(&app.hid) == 1 && app.hid.mouse_buttons == 2);
    usb_host_task();
    CHECK(polls[3][0] == saved_poll);
    tuh_umount_cb(3);
    // EPX busy or a pending unrelated completion: fail without touching them.
    unsigned saved_transactions = epx_transactions;
    test_dpram.epx_buf_ctrl = USB_BUF_CTRL_AVAIL;
    CHECK(!f310_probe_epx(3) && test_dpram.epx_buf_ctrl == USB_BUF_CTRL_AVAIL);
    test_dpram.epx_buf_ctrl = 0x6000u;
    test_usb.buf_status = 4u;
    CHECK(!f310_probe_epx(3) && test_usb.buf_status == 4u);
    CHECK(usb_irq_enabled && test_usb.int_ep_ctrl == 0x3eu &&
          epx_transactions == saved_transactions);
    test_usb.buf_status = 0;
    // CRC is not a DATA PID mismatch; don't claim resynchronisation.
    epx_index = 0;
    epx_results[0] = EPX_CRC;
    CHECK(!f310_probe_epx(3) && usb_irq_enabled && test_usb.int_ep_ctrl == 0x3eu);
    // Disconnect during the private transfer: keep the root event pending.
    epx_index = 0;
    epx_results[0] = EPX_DISCONNECT;
    CHECK(!f310_probe_epx(3) && usb_irq_enabled && test_usb.int_ep_ctrl == 0x3eu);
    CHECK(test_usb.ints & USB_INTS_HOST_CONN_DIS_BITS);
    test_usb.ints = 0;
    CHECK(!epx_unsafe);
    // Simulate TinyUSB's recursive downstream callbacks on hub removal.
    root_connected = false;
    tuh_umount_cb(2); tuh_umount_cb(4); tuh_umount_cb(1);
    usb_host_task();
    CHECK(usb_host_diag.stage == USB_WAITING && !usb_host_diag.active_devices);
    CHECK(!usb_host_diag.active_keyboards && !usb_host_diag.active_mice &&
          !usb_host_diag.active_gamepads && !hid_input_any_key_down(&app.hid));
    CHECK(!hid_input_buttons(&app.hid) && !app.hid.mouse_buttons);
    puts("USB host callback lifecycle tests passed");
    return 0;
}
