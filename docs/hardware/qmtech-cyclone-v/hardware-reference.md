# Hardware reference

Sources: [core](schematics/core-board-v02.pdf) sheets 1–4; [daughterboard](schematics/daughterboard-v05.pdf) sheet 1. Schematic facts and proposed uses are distinct.

| Item | As drawn | Proposed use |
| --- | --- | --- |
| Core FPGA | 5CEFA5F23I7N (owner confirmed 2026-12-16) | Internal 65C02-compatible CPU, MMU/IOU, memory/video and services |
| Oscillator | 50 MHz at M9 (core sheet 2) | PLL reference |
| SDRAM | MN1/MN2 W9825G6KH-6, parallel x16, shared command, 4 DQM | 64 MiB total, 32-bit bus |
| Configuration | N25Q128A (16 MiB), JTAG and AS/PS | Bitstream; optional resources only after flash map qualification |
| RP2040 | U2, 12 MHz crystal, W25Q16 2 MiB flash | USB host, peripheral services, network stack |
| Video | J7 resistor DAC, RGB565, H/V sync | Native VGA |
| Ethernet | U6 RTL8211EG GMII | FPGA MAC; RP2040 TCP/IP |
| SD | J9 microSD, native 4-bit wiring | Initially SPI routing to RP2040 or FPGA block controller |
| RTC | No independent battery-backed RTC drawn | Network time, optional PMOD RTC |
| USB | Mini connector data/GND, VBUS and ID unconnected | Fixed host with protected external 5 V |
| Controls | core KEY1/KEY2, LED_D1/LED_D2, nCONFIG; daughter RP2040 button/LED/reset/BOOTSEL | Bring-up and diagnostics |

Core sheet 1: regulated 5 V ONLY at JP1/VIN; TPS563201 converters for 3.3, 2.5 and 1.1 V. 3.3 V is FPGA I/O, SDRAM and daughter peripheral rail; 2.5 V auxiliary/PLL, 1.1 V core. Both core headers have VIN at 63/64, ground at 1/2,5/6,61/62, 3.3 V at 3/4. Daughter 63/64 NC. Do not connect 5 V to a 3.3 V signal. Actual current budget, thermal conditions and supply transients remain unmeasured.

Owner confirmed U5→J3 and U6→J2, pin 1 to pin 1 on both, and the full fitted device marking. PCB trace lengths remain unknown. Review actual pin/fitter/timing reports before programming. No external Apple II card support required for proposed FPGA target; retain virtual slot semantics. MAX II reference remains unchanged.
