# RP2040 interface

Source: daughter sheet 1, U2/J2/J3. 24 GPIO signals reach core headers; 4 JTAG, one key, one LED are separate. Core mating confirmed: J3→U5, J2→U6, pin 1→pin 1.

| RP2040 pin | Daughterboard net |
| --- | --- |
| GPIO0 | J3_IO7 |
| GPIO1 | J3_IO8 |
| GPIO2 | J2_IO44 |
| GPIO3 | J2_IO43 |
| GPIO4 | J2_IO42 |
| GPIO5 | J2_IO41 |
| GPIO6 | J2_IO40 |
| GPIO7 | J2_IO39 |
| GPIO8 | J2_IO38 |
| GPIO9 | J2_IO37 |
| GPIO10 | J2_IO36 |
| GPIO11 | J2_IO35 |
| GPIO12 | J2_IO34 |
| GPIO13 | J2_IO33 |
| GPIO14 | J2_IO32 |
| GPIO15 | J2_IO31 |
| GPIO20 | J2_IO30 |
| GPIO21 | J2_IO29 |
| GPIO22 | J2_IO28 |
| GPIO23 | J2_IO27 |
| GPIO26 | J2_IO26 |
| GPIO27 | J2_IO25 |
| GPIO28 | J2_IO16 |
| GPIO29 | J2_IO15 |

GPIO16 TMS, 17 TDI, 18 TDO, 19 TCK at J1; GPIO24 user key SW2 (active low), GPIO25 LED D1. SW1 BOOTSEL acts on flash CS, SW3 RUN reset, JP4 SWD. Dedicated QSPI flash: schematic specifies W25Q16 (2 MiB); actual owner SWD probe on 2026-12-11 detected W25Q64FV/JV (JEDEC EF 40 17, 8 MiB). Two independent complete 8,388,608-byte reads matched SHA-256 `8aec8f07bfc3d9482c2dd90df6e0a66cafbcc6261e3235cfd2f8b07bb07c10bb`. Original flash remains preserved; restoration has not been tested. The native SDK board definition uses the detected 8 MiB capacity. USB_DP/DM go to J4, not FPGA.

## Phase 7 first-fit transport

RP2040 SPI0 master, FPGA SPI slave. GPIO4–GPIO7 are a valid SPI0 mux group (RP2040 datasheet GPIO function table). The following assignment is selected for the first fit; it does not change the existing mailbox ABI. Firmware should drive GPIO5 CS manually as SIO if hardware CS framing cannot hold it over the complete legacy 13/14-edge transaction.

| RP GPIO | Function | DB net | FPGA ball | Direction (FPGA) |
| --- | --- | --- | --- | --- |
| 4 | SPI0 RX / MISO | J2_IO42 | U11 | Output |
| 5 | SPI0 CSn | J2_IO41 | U12 | Input |
| 6 | SPI0 SCK | J2_IO40 | V9 | Input |
| 7 | SPI0 TX / MOSI | J2_IO39 | V10 | Input |

The FPGA SPI input CS has a weak pull-up; RP firmware must explicitly establish CS high, SCK low and MOSI defined before opening a frame. The initial FPGA can run without firmware; `irq_n`, `nmi_n` and `abort_n` are held high (inactive). Debug/IRQ/reset wiring, RP2040 LED GPIO, SD routing and Ethernet remain deferred. The other twenty connected GPIOs are unassigned/tri-stated for this fit.

## Further transport work

Preserve existing Apple IOMEM SPI mailbox ABI at first. RP2040 master, FPGA slave; use the assigned SPI0 group above; agree IRQ and reset/ready as required, with explicit directions. Existing UART GPIO28 TX/GPIO29 RX convention is a firmware choice, not dedicated hardware. Reserve another SPI peripheral or PIO for SD routing and optional parallel/PIO Ethernet FIFO bus. No need to consume JTAG pins. Use documented CDC, synchronized reset, safe output enables, transaction framing and flow control. FPGA and RP2040 clocks independent; no combinational cross-domain multi-bit capture.

RP2040 firmware bring-up: UART/timer, communication loopback, keyboard/mouse USB host with powered adapter, SD, then Ethernet. No assumed protocol performance; benchmark. RTC software/network synchronization loses time on power loss unless external retained clock supplied.
