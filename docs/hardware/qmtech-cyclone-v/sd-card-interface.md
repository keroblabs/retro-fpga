# MicroSD interface

Source: daughter sheet 1 J9. All four data lines and command/clock are connected; 3.3 V supply, 4.7 k pullups on command/data. Card-detect contact shown without FPGA signal.

| J9 signal | DB net via core U5 | FPGA ball | SPI use |
| --- | --- | --- | --- |
| DAT0 | J3_IO10 | D19 | MISO input |
| DAT1 | J3_IO9 | E19 | Unassigned; board pull-up |
| DAT2 | J3_IO14 | A19 | Unassigned; board pull-up |
| DAT3 | J3_IO13 | A20 | Active-low CS output |
| CMD | J3_IO12 | B20 | MOSI output |
| CLK | J3_IO11 | C20 | SCLK output |

The FPGA SD master owns the socket directly in SPI mode 0; it is not a
pass-through from the RP2040. The RP2040 uses its separate J2 SPI pins for
IOMEM and supplies only the firmware download at reset. The Apple CPU uses
the SD master at `$C0F4–$C0FC`; IOMEM remains at `$C0F1–$C0F3`.

Quartus routes the four SD pins as 3.3-V LVTTL. CS and MOSI are high and SCK
low in reset. The card-detect contact is not routed, so the FPGA reports
presence once out of reset and relies on bounded command errors for a missing
card. Insert media before reset; hot-swap is not qualified. J9 and the RP2040
link can be active at the same time without sharing pins.

The active run rate is 6.294 MHz at 50.35 MHz (12.588 MHz at 100.7 MHz).
The SDC uses provisional 10 ns for the FPGA output leg (including clock
insertion) and 8 ns for MISO capture, with at least four master cycles
between SCK edges. Before timing sign-off, verify
the actual fitter pin and timing reports and measure mode-0 timing on the
socket with representative media. See the [SD implementation](../../../rtl/apple_fpga/rtl_fpga/sdcard/spi_sdcard_implementation.md)
and [Fedora media preparation](../../../rtl/apple_fpga/rtl_fpga/sdcard/sdcard-fedora.md).
