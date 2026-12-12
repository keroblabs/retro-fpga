# Apple SoC integration

[apple_soc_top.v](apple_soc_top.v) integrates P65C816, `mmu_addr`,
`softswitch`, slot-7 `spi_sdcard_block`, slot-2 `uart_block`, a synchronous
4 KiB boot PROM, and `apple_vga_memory` with its caches and SDRAM controller.
It exposes VGA, SDRAM, SPI, UART, cassette, speaker and game-port GPIO pins,
CPU/MMU observation signals, and all soft-switch states, including
`SW_INTC3ROM`, annunciators and LC prewrite.

## Address and read-data routing

The CPU's full 24-bit address passes through `mmu_addr`, then through the
existing CPU shuffle/cache path inside `apple_vga_memory`. Video addresses
bypass CPU translation. Only bank zero uses Apple IIe address decoding;
nonzero banks remain directly accessible SDRAM, including firmware backing.

| Select | Owner and behavior |
| --- | --- |
| `SDRAM_N=0` | RAM reads/writes, Apple firmware reads at `$FF:xxxx`, and slot firmware reads at `$E3:xxxx` |
| `C0XX_N=0` | Bank-zero `$C000–C0FF`; never a CPU SDRAM access |
| `BOOTLDR_N=0` | Internal firmware read redirected to boot PROM, offset `cpu_addr[11:0]` |
| `spi_bus_cs=1` | Slot-7 reads, `$C0F0–C0FF` |
| `uart_bus_cs=1` | Slot-2 reads, `$C0A0–C0A3`; remaining offsets are unimplemented |
| `softsw_bus_cs=1` | Soft-switch status, GPIO input and bank-selector reads |

`RAM_EN_N`, `ROM_EN_N`, `IOSEL_N` and `IOSTB_N` remain exposed for debug.
`SDRAM_N` is the raw address decode; `cpu_sdram_n` additionally suppresses
accesses while the CPU is held in reset and during `VPA=VDA=0` internal cycles.
Peripheral side effects and read selects also require a valid bank-zero I/O
access. Protected firmware writes select no SDRAM; enabled Language Card
writes still reach the RAM beneath firmware/boot reads. Unimplemented I/O
reads return `$FF`; a floating-bus/keyboard implementation is not included.

The bridge consumes deselected CPU phases with one `cpu_done` pulse and no
`cpu_rdata_valid`, cache request, invalidation, or SDRAM read/write. It preserves
the alternating video phase and offers the unused slot for refresh. The SoC
captures local read data and sends that result to P65C816. SPI reads capture
the current buffer byte before its pointer advances; UART and PROM reads are
captured one master clock after acceptance. This also avoids repeating read
side effects throughout a CPU half-phase.

## CPU and clocks

Supply a supported PLL master clock at `clk`: 100.7 MHz or 50.35 MHz. All
sequential blocks use that clock. `cpu_clk` is an observation waveform;
`cpu_rise_ce` and `cpu_fall_ce` are master-clock enables. Hold `reset_n` low
while the PLL is unlocked and release it synchronously to `clk`.
The UART retains its synchronous reset interface. A separate two-stage reset
synchronizer clears on SoC reset assertion and releases its UART reset signal
after two master-clock edges, before CPU traffic is enabled.

P65C816 remains reset until `apple_vga_memory.cpu_ready`, after SDRAM
initialization and its initial video read. Its `WE_N` directly supplies
`cpu_rw` (`1=read`), `A_OUT` supplies the full 24-bit address, and `D_OUT/D_IN`
supply write/read data. `cpu_m1=VPA && VDA` selects the instruction cache;
`VPA || VDA` qualifies bus accesses. Valid vector reads remain enabled.

The high half-phase accepts the stable CPU request. At `cpu_fall_ce`, the CPU
advances only if the bridge has completed that slot (`RDY_IN`). This leaves
the low/video half-phase for its next address to settle. `cpu_core_ready`
exposes P65C816's actual `RDY_OUT`; `cpu_ce` exposes its offered enable.
UART receive/transmit IRQs are ORed into the external active-low `irq_n`.
`nmi_n` and `abort_n` connect directly to the CPU core; their instruction-level
behavior is that of the existing P65C816 implementation.

Phases keep their fixed cadence. A missed completion holds the CPU and sets
sticky `cpu_bus_error`; the existing bridge reports `phase_overrun`. These
are diagnostics, not a general variable-latency bus arbitration mechanism.

## Soft switches and boot image

Any read or write to `$C020–C02F` toggles `cas_sig_out`; `$C030–C03F`
similarly toggles `speaker_out`. Both outputs reset low and change once per
accepted CPU access. These output strobes do not claim the read bus.

`$C060–C067` read `cas_sig_in`, `button_0_in`, `button_1_in`, `button_2_in`,
`paddle_0_in`, `paddle_1_in`, `paddle_2_in` and `paddle_3_in`, respectively,
in bit 7, with bits 6:0 zero. `$C068–C06F` mirror those inputs. These are
direct GPIO levels; writes are ignored and paddle timing/trigger logic is
external to this module. All ten signals are ports of `apple_soc_top`.

The MMU receives raw PAGE2. Video receives `PAGE2 && !80STORE`; DHIRES,
80COL, alternate charset, text, mixed mode and hires connect to the video
controller. `$C019` uses true vertical blanking (`v_count >= 480`), remaining
active during horizontal porches. `color_enable` remains an external input.

The display retains the existing packed MAIN/AUX layout. With `mem_instance=0`
it reads banks `$00/$01`. `SW_BANK_SEL` selects extended AUX for CPU storage;
it does not redirect the video AUX lane. `mem_instance` selects the complete
1 MiB video region, not an arbitrary AUX bank. Use zero for the legacy display.

The default boot image is [bootrom.hex](../apple_vga/bootrom.hex), currently
byte-for-byte identical to `charmap.hex`. It is an implementation placeholder,
not executable boot firmware. Replace its contents with a compiled 4 KiB image,
including the reset vector at offsets `$FFC/$FFD`; retain the file path or
override `BOOT_ROM_FILE`. Paths resolve from the build/simulation working
directory (the scripts use the repository root). `CHAR_ROM_FILE` selects the
independent character image. `$C04E` disables the overlay and `$C04F` enables it.
Run overlay/Language Card handovers from ordinary RAM when changing the mapping
of the currently executing ROM window.

## Interface changes and verification

Existing `apple_vga_memory` and `sdram_mmu_bridge` users must drive the new
active-low `cpu_sdram_n` input; tie it low for an all-SDRAM standalone client.
`mmu_addr` now takes `CLK`; `PHI_0` is a one-master-clock access enable for
slot/C8 state, rather than a generated clock. All in-tree clients were updated.
`apple_vga` and `apple_vga_memory` additionally export `v_blanking`.

Run from the repository root:

```sh
(cd verilog/apple_soc_top && ./build.sh apple_soc_top.v)
bash verilog/apple_soc_top/tests/run_soc_tests.sh
```

Lint runs at both supported clocks; warnings are fatal, with documented,
file-scoped exclusions for existing CPU/UART unused declarations and open ALU
outputs. Reset-style warnings remain enabled. The fixture checks UART reset
release timing and short reset pulses between master-clock edges.
The timed integration fixture executes assembled 65C816 instructions against
the actual SoC and the independent pin-level SDRAM model, at both clocks and
CAS latencies 2/3. It covers reset vectors, boot handover, instruction/data
caches, MAIN/AUX/extended banks, LC banking, internal/external firmware,
protected writes, exact slot/bank qualification, cassette/speaker toggle
aliases, GPIO input levels and mirrors, UART TX/RX interrupt signals,
SPI buffer auto-increment reads, and a complete raster's video/refresh traffic.
Only the simulated PROM contents are replaced by the test fixture. The
checked-in boot image remains the requested placeholder. FPGA synthesis and
board timing are separate verification steps.
