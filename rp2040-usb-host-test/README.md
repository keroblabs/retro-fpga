# RP2040 USB Keyboard Host Test

Test firmware that turns an **RP2040 (Raspberry Pi Pico) into a USB host** with no
extra controller chip, using the PIO peripheral to bit-bang USB full-speed on two
GPIOs — based on [Pico-PIO-USB](https://github.com/sekigon-gonnoc/Pico-PIO-USB)
and TinyUSB.

Plug in a USB keyboard and watch key presses appear on your PC over the Pico's
Plug in a USB keyboard and watch key presses appear on your terminal over UART0
(GP17 TXD / GP18 RXD, 115200 baud) — no PC-side driver, just an adapter.

```
  USB keyboard ──> D-/D+ GPIOs (bit-banged by PIO, core1)
                        │
                   [RP2040] TinyUSB host stack + Pico-PIO-USB HCD
                        │
  PC <── UART log ───── GP17 TXD / GP18 RXD @ 115200 (core0 drains the ring)
```

## What the firmware does

* Console output over **UART0 on GP17 (TXD) / GP18 RXD)** at 115200 baud — hook up a
  USB-UART adapter. No USB device stack is compiled in.
* Host stack bit-bangs USB on two GPIOs via PIO; runs SOF-critical work on **core1**.
* On device mount it logs `VID:PID` and the HID protocol, then polls reports:

```
[HID] mounted: dev=2 iface=0 VID:046D PID:C52B protocol=Keyboard
            -> keyboard detected, starting report polling
[KBD] PRESS A         
            modifiers: (none)
[KBD] UP    A         
[KBD] PRESS LSFT      <- you pressed and held LShift
            modifiers: (none)
[KBD] PRESS A         
            modifiers: LSFT     <- 'a' while holding shift
```

Press/release events are printed with human-readable names where known
(letters, digits, Enter/Esc/Tab/Space/arrows/F1–F12/Home/End/PgUp/PgDn);
unknown keys print as raw `0xNN`. A mouse plugged in gets a simple button/x/y/wheel line too.

## Quick start (Linux/macOS with an ARM GCC toolchain)

```
sudo apt install gcc-arm-none-eabi cmake ninja-build git python3   # Debian/Ubuntu
git clone <this folder>
cd rp2040-usb-host-test
./build.sh                 # clones pico-sdk (default tag 2.3.1) + tinyusb master + Pico-PIO-USB, builds
# -> build/firmware/keyboard_host_test.uf2
```

`build.sh` handles everything: it fetches pico-sdk (default tag **2.3.1**, override with `PICO_SDK_TAG=2.1.0`), switches its TinyUSB
submodule to **master** (the PIO host port only exists there), clones Pico-PIO-USB,
then configures and builds. For a Pico 2 / RP2350 board use `PICO_BOARD=pico2 ./build.sh`.

### Manual build (if you already have the deps)

```
git clone --branch 2.1.0 https://github.com/raspberrypi/pico-sdk.git     # tags have no 'v'!
git -C pico-sdk submodule update --init lib/tinyusb
git -C pico-sdk/lib/tinyusb fetch && git -C pico-sdk/lib/tinyusb checkout origin/master
git clone https://github.com/sekigon-gonnoc/Pico-PIO-USB.git

# layout: this project folder + deps/pico-sdk + deps/Pico-PIO-USB
export PICO_SDK_PATH=/path/to/pico-sdk
cmake -S . -B build -DPICO_BOARD=pico && cmake --build build
```

Verified build here: pico-sdk **2.3.1** + tinyusb master + ARM GCC **12.3.1** (`pico` board).
The upstream Pico-PIO-USB CI additionally tests pico-sdk 1.5.1 / 2.0.0 / 2.1.0 with
GCC 12.x. Note: those older SDKs can fail to configure on very new host toolchains
(GCC 15+) because their bundled `pioasm` lacks `<cstdint>` includes — use tag 2.3.1+ there.
Two harmless `-Wdeprecated-declarations` warnings (tuh_init/tud_init → tusb_init) may
appear with current TinyUSB master; they are expected and safe to ignore.

## Using it

1. Hold **BOOTSEL**, plug the Pico into your PC, release → drag `keyboard_host_test.uf2`
   onto the drive.
2. Connect a USB-UART adapter to **GP17 (adapter RXD)** and **GP18 (adapter TXD)**,
   common ground, then open it at **115200 8N1** (e.g. `picocom -b 115200 /dev/ttyUSB0`).
3. Wire your keyboard to the PIO host pins and power it (see below).
4. You should see the "ready" banner, then mount + keystroke lines as you type.

## Hardware notes (summary — see the Pico-PIO-USB README for details)

* Two GPIOs for D+ / D− with **~22 Ω series resistors**; keep wires short.
* The keyboard needs **5 V VBUS** from the Pico: switch it with a GPIO-driven
  MOSFET/load switch. The native USB connector cannot power a downstream device.
* Default pins come from `PIO_USB_DEFAULT_CONFIG` in the library's
  `src/pio_usb_configuration.h` — edit that file (or pass your own
  `pio_usb_configuration_t` in `core1_main`) to use different GPIOs.
* Hubs are supported but less reliable than a direct connection with bit-banging;
  long/untwisted wires and electrical noise will cause enumeration failures.
* Optional LED feedback: rebuild with `-DKBD_TEST_LED_PIN=25` (on-board LED of a
  Pico W) via `target_compile_definitions` in `firmware/CMakeLists.txt`; the LED
  lights while any keyboard key or modifier is physically held.

## Project layout

```
rp2040-usb-host-test/
├── build.sh               one-shot dependency fetch + build
├── CMakeLists.txt         top-level project (pico-sdk import, adds deps + firmware)
└── firmware/
    ├── CMakeLists.txt     target; links pico_stdlib, pico_pio_usb,
    ├── CMakeLists.txt     target; links pico_stdlib, pico_pio_usb, tinyusb_host
    │                      and the PIO USB HCD/DCD sources
    ├── tusb_config.h      TinyUSB config (CDC console + 4 HID devices + hub)
```

## Troubleshooting

| Symptom | Likely cause |
|---|---|
| Nothing prints on the terminal | Adapter on GP17/GP18 (not swapped), common ground, 115200 baud; reflash holding BOOTSEL if unresponsive |
| Banner prints but keyboard never mounts | No 5 V on the host port (VBUS switch), swapped D+/D−, missing series resistors, cable too long |
| Mounts once then errors | Bit-bang latency — reduce other core1 work, shorter wires, or try a hub off a *native* port instead |
| Garbled keystrokes | Keyboard is low-speed and needs LS/FS handling — should work (LS host is supported), but check wiring quality first |

## References

* [Pico-PIO-USB](https://github.com/sekigon-gonnoc/Pico-PIO-USB) — the PIO USB library (this firmware derives from its `host_hid_to_device_cdc` example)
* [TinyUSB](https://github.com/hathach/tinyusb) — device + host stack (`src/portable/raspberrypi/pio_usb/`)
* [Adafruit: USB Host on RP2040 with PIO](https://blog.adafruit.com/2022/12/28/usb-host-on-rp2040-with-pio/) — the demo that popularized this trick
