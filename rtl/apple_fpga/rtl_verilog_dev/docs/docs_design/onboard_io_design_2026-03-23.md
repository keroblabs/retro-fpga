# Onboard I/O Controller RTL Design Document

**Date**: 13 May 2026 (revision)  
**Module**: `onboard_io` — [rtl/onboard_io.v](../../rtl/onboard_io.v)  
**Status**: Design — partitioning + disk-block addendum  
**Related**:
- [onboard_io_spec.txt](onboard_io_spec.txt) (original spec)
- [apple2-disk-ii-reference.md](../docs_architecture/apple2-disk-ii-reference.md) (architecture ref for §15 disk block)

**Revision history**:
- 13 May 2026 (rev 2) — Module partitioning **completed** (phases B + C of §15.5). `rtl/onboard_io.v` is now a thin structural wrapper instantiating `io_addr_decode`, `io_spi_slave`, `io_keyboard`, `io_paddles`, `io_buttons`, `io_audio_cass`, `io_comm_channels`, `io_disk_ii` under `rtl/onboard_io/`. Co-simulation strategy doc added — see [apple2_cosim_strategy.md](apple2_cosim_strategy.md).
- 13 May 2026 — Added §15 Module Partitioning, §16 Disk II Controller Block. Paddle trigger changed from write-only to any-access (per Apple II reference hardware). Comm-channel TX-full backpressure documented. Cleared open items #2 and #5.
- 23 March 2026 — Original release.

---

## 1. Purpose

The `onboard_io` module implements a dedicated onboard I/O controller as synthesizable Verilog RTL. It provides:

- Keyboard data input via SPI slave bus, with bit-7 strobe protocol matching the Apple II keyboard interface.
- Paddle timer logic: four 11-bit counters loaded via SPI, triggered by any CPU access to $C070, decrementing per CPU clock cycle.
- External button override via SPI (OR logic for inverted button inputs).
- Speaker and cassette output toggles ($C030, $C020).
- Input MUX at $C060–$C067 returning cassette input, button states, and paddle timer status on bit 7.
- Four bidirectional communication channels (0–3) between the CPU and SPI master, each with TX/RX data registers, status flags, and **TX-full backpressure** (CPU writes blocked when the previous byte has not been consumed).
- Disk II controller (slot 6, `$C0E0`–`$C0EF`) that translates the standard Wozniak-style soft switches into a nibble-data exchange with the SPI master (see §15–§16).
- SPI slave interface with clock domain crossing for host communication.

Internally the module is partitioned into clean sub-blocks (see §15) for testability and reuse.

---

## 2. Module Interface

### 2.1 Inputs

| Signal          | Width | Description                                        |
|-----------------|-------|----------------------------------------------------|
| `clk`           | 1     | System clock                                       |
| `reset_n`       | 1     | Active-low asynchronous reset                      |
| `cpu_addr`      | 8     | CPU address bus (low 8 bits: $C0xx)                |
| `cpu_din`       | 8     | CPU write data                                     |
| `cpu_rw`        | 1     | Direction: 1 = read, 0 = write                     |
| `cpu_phi`       | 1     | CPU clock enable (one cycle per phi)               |
| `cs_onboard_io` | 1     | Chip select for onboard I/O space (active high)    |
| `spi_sck`       | 1     | SPI clock (from master)                            |
| `spi_mosi`      | 1     | SPI Master Out Slave In                            |
| `spi_cs_n`      | 1     | SPI chip select (active low)                       |
| `cassette_in`   | 1     | Cassette data input (active-high)                  |
| `btn0`          | 1     | Button 0 (open-apple / joystick button 0)          |
| `btn1`          | 1     | Button 1 (closed-apple / joystick button 1)        |
| `btn2`          | 1     | Button 2 (shift-key mod / joystick button 2)       |

### 2.2 Outputs

| Signal           | Width | Description                                           |
|------------------|-------|-------------------------------------------------------|
| `cpu_dout`       | 8     | Read data to CPU                                      |
| `onboard_bus_cs` | 1     | Onboard I/O has been selected (active high)           |
| `spi_miso`       | 1     | SPI Master In Slave Out                               |
| `speaker_out`    | 1     | Speaker toggle output ($C030, toggles on any access)  |
| `cassette_out`   | 1     | Cassette output toggle ($C020, toggles on any access) |

---

## 3. Architecture

### 3.1 Block Diagram

```
                        ┌────────────────────────────────────────────┐
                        │              onboard_io                    │
  cpu_addr[7:0]  ──────►│                                            │
  cpu_din[7:0]   ──────►│  ┌──────────────┐    ┌─────────────────┐   │──► cpu_dout[7:0]
  cpu_rw         ──────►│  │   Address    │    │   CPU Read      │   │──► onboard_bus_cs
  cpu_phi        ──────►│  │   Decode     │───►│   Data MUX      │   │
  cs_onboard_io  ──────►│  └──────┬───────┘    └─────────────────┘   │
  clk            ──────►│         │                                  │
  reset_n        ──────►│  ┌──────▼───────┐                          │
                        │  │  Keyboard    │   ┌──────────────────┐   │──► speaker_out
                        │  │  Registers   │   │  Speaker &       │   │──► cassette_out
                        │  └──────────────┘   │  Cassette Toggle │   │
                        │                     └──────────────────┘   │
  spi_sck        ──────►│  ┌──────────────┐                          │──► spi_miso
  spi_mosi       ──────►│  │  SPI Slave   │    ┌─────────────────┐   │
  spi_cs_n       ──────►│  │  (CDC +      │───►│  Paddle         │   │
                        │  │   Shift Reg  │    │  Counters (x4)  │   │
                        │  │   + Readback)│    └─────────────────┘   │
                        │  └──────┬───────┘                          │
  cassette_in    ──────►│         │            ┌─────────────────┐   │
  btn0           ──────►│  ┌──────▼───────┐    │  Comm Channels  │   │
  btn1           ──────►│  │  Button      │    │  (0–3, bidir)   │   │
  btn2           ──────►│  │  Override    │    └─────────────────┘   │
                        │  └──────────────┘                          │
                        └────────────────────────────────────────────┘
```

### 3.2 Functional Blocks

1. **Address Decode** — Combinational decode of `cpu_addr` into sub-region selects: keyboard data ($C00x), keyboard strobe clear ($C01x), cassette toggle ($C02x), speaker toggle ($C03x), input MUX ($C060–$C067), paddle trigger ($C07x), and comm channel data/status ($C096/$C097, $C0A6/$C0A7, $C0C6/$C0C7, $C0D6/$C0D7).

2. **SPI Slave** — Clock domain crossing (double-flop synchronizers for SCK, MOSI, CS_N), 16-bit shift register (MSB-first), and frame latch. On CS deassertion after 16 bits, the frame is split into address A[4:0] and data D[10:0]. MISO outputs read-back data on SCK falling edge.

3. **SPI Read-Back Register** — Registered 16-bit value loaded on frame completion, shifted out via MISO on the next SPI frame. Data-read addresses (0x07/09/0B/0D) capture a snapshot of the channel's TX data as `{8'b0, comm_tx_data[ch]}`. All other addresses load the default readback format (see §4.4).

4. **Keyboard Registers** — 7-bit key code (`kbd_data`) and 1-bit strobe (`kbd_strobe`). SPI write to address 0x00 loads the key code and sets the strobe. CPU write to $C01x clears the strobe. CPU read of $C00x returns `{kbd_strobe, kbd_data}`.

5. **Paddle Counters** — Four 11-bit counters with SPI-loaded target values. CPU write to $C070 triggers all paddles: sets all active bits high and loads counters from SPI values. Counters decrement on each `cpu_phi`. When a counter reaches zero, its active bit clears. The active bit is read via the input MUX at $C064–$C067.

6. **Button Override** — SPI address 0x06 provides a 3-bit override register. Effective button = physical input OR override (matching inverted-logic convention: 0=pressed, 1=released).

7. **Communication Channels** — Four bidirectional byte channels (0–3) between the CPU and SPI master. Each channel has TX data/pending (CPU→SPI) and RX data/full (SPI→CPU) registers. Nonblocking assignment priority ensures no data loss on simultaneous access.

8. **Speaker & Cassette Toggle** — Single-bit toggle registers. Any CPU access (read or write) to $C030 toggles `speaker_out`; any access to $C020 toggles `cassette_out`.

9. **CPU Read Data MUX** — Combinational mux selecting the appropriate read data for the CPU based on address decode: keyboard data, keyboard strobe status, input MUX (cassette, buttons, paddles on bit 7), comm channel RX data, or comm channel status.

---

## 4. SPI Slave Protocol

### 4.1 Frame Format

The SPI bus uses a 16-bit frame, MSB-first:

```
Bit:  15  14  13  12  11  10   9   8   7   6   5   4   3   2   1   0
      A4  A3  A2  A1  A0  D10  D9  D8  D7  D6  D5  D4  D3  D2  D1  D0
      |----address----|  |------------------data--------------------|
```

- **A[4:0]**: 5-bit register address (0x00–0x1F)
- **D[10:0]**: 11-bit data payload

### 4.2 Clock Domain Crossing

All SPI signals are synchronized into the `clk` domain using double-flop synchronizers. SCK uses a 3-stage synchronizer to detect rising and falling edges reliably:

| Signal     | Synchronizer Depth | Edge Detection           |
|------------|-------------------|--------------------------|
| `spi_sck`  | 3 stages          | Rising: `01` pattern     |
|            |                   | Falling: `10` pattern    |
| `spi_mosi` | 2 stages          | Sampled on SCK rise      |
| `spi_cs_n` | 2 stages          | Level: active when low   |

### 4.3 Timing

1. Master asserts CS_N (low).
2. On CS assertion rising edge (first cycle CS is active), `spi_tx_reg` is loaded from `spi_readback` (prepared by the previous frame's completion).
3. Master clocks 16 bits on SCK, data sampled on rising edge.
4. Slave shifts out MISO on SCK falling edge from `spi_tx_reg` (MSB first).
5. Master deasserts CS_N (high).
6. Slave checks `spi_bit_cnt == 16`; if fewer than 16 bits were clocked, the frame is **silently discarded** (no latch, no side effects).
7. If valid (16 bits), slave latches the 16-bit frame into `spi_addr`/`spi_data` and asserts `spi_frame_valid` for one clock cycle.

### 4.4 MISO Read-Back Format (16-bit)

The `spi_readback` register determines what MISO shifts out during the **next** SPI frame:

| Condition                        | spi_readback[15:0]                                  |
|----------------------------------|-----------------------------------------------------|
| Last frame addr = 0x07/09/0B/0D  | `{8'b0, comm_tx_data[ch]}`                          |
| All other addresses (default)    | `{5'b0, kbd_strobe, 2'b0, comm_agg_status[7:0]}`   |

Default readback bit layout:

| Bit   | Content                    |
|-------|----------------------------|
| 15–11 | 0 (reserved)               |
| 10    | `kbd_strobe`               |
| 9–8   | 0 (reserved)               |
| 7–0   | `comm_agg_status` (§11.3)  |

This allows the SPI master to poll keyboard + channel status without sending an explicit status request.

---

## 5. SPI Address Map

| Address | Name                  | Width | Access | Description                                              |
|---------|-----------------------|-------|--------|----------------------------------------------------------|
| 0x00    | Keyboard Data         | 7     | Write  | D[6:0] = key code. Sets bit-7 strobe automatically.     |
| 0x01    | Keyboard Strobe Status| 1     | Read   | Master reads bit-7 to check if key was consumed.         |
| 0x02    | Paddle 0 Counter      | 11    | Write  | D[10:0] = paddle 0 counter load value.                  |
| 0x03    | Paddle 1 Counter      | 11    | Write  | D[10:0] = paddle 1 counter load value.                  |
| 0x04    | Paddle 2 Counter      | 11    | Write  | D[10:0] = paddle 2 counter load value.                  |
| 0x05    | Paddle 3 Counter      | 11    | Write  | D[10:0] = paddle 3 counter load value.                  |
| 0x06    | External Buttons      | 3     | Write  | D[2:0] = button override (OR with physical inputs).      |
| 0x07    | Comm Ch0 TX Data      | 8     | Read   | CPU→SPI data. Reading clears `tx_pending[0]`.           |
| 0x08    | Comm Ch0 RX Data      | 8     | Write  | SPI→CPU data. Writing sets `rx_full[0]`.                |
| 0x09    | Comm Ch1 TX Data      | 8     | Read   | CPU→SPI data. Reading clears `tx_pending[1]`.           |
| 0x0A    | Comm Ch1 RX Data      | 8     | Write  | SPI→CPU data. Writing sets `rx_full[1]`.                |
| 0x0B    | Comm Ch2 TX Data      | 8     | Read   | CPU→SPI data. Reading clears `tx_pending[2]`.           |
| 0x0C    | Comm Ch2 RX Data      | 8     | Write  | SPI→CPU data. Writing sets `rx_full[2]`.                |
| 0x0D    | Comm Ch3 TX Data      | 8     | Read   | CPU→SPI data. Reading clears `tx_pending[3]`.           |
| 0x0E    | Comm Ch3 RX Data      | 8     | Write  | SPI→CPU data. Writing sets `rx_full[3]`.                |
| 0x0F    | Aggregated Status     | 8     | Read   | All channel TX/RX flags in one byte (see §11.3).        |
| 0x10    | Disk Status           | 11    | Read   | Read-only snapshot of disk-controller state (see §16.3).|
| 0x11    | Disk Data             | 8     | R/W    | Nibble data exchange with disk read/write latch (§16.4).|
| 0x12–0x1F | Reserved            | —     | —      | Reserved for future expansion.                           |

---

## 6. CPU Address Map

### 6.1 Keyboard ($C00x / $C01x)

| Address   | R/W   | Description                                                |
|-----------|-------|------------------------------------------------------------|
| $C00x     | Read  | D[7] = strobe (key available), D[6:0] = key code          |
| $C01x     | Write | Clear keyboard strobe (bit 7)                              |
| $C01x     | Read  | D[7] = strobe status                                       |

The keyboard strobe protocol:
1. SPI master writes key code to address 0x00 → `kbd_strobe` set to 1.
2. CPU reads $C00x → sees bit 7 high, key code in bits 6:0.
3. CPU writes $C01x → `kbd_strobe` cleared to 0.
4. SPI master reads address 0x01 → sees strobe = 0, key was consumed.

### 6.2 Audio & Cassette ($C020 / $C030)

| Address | R/W | Description                              |
|---------|-----|------------------------------------------|
| $C020   | Any | Toggle `cassette_out` (any access)       |
| $C030   | Any | Toggle `speaker_out` (any access)        |

### 6.3 Input MUX ($C060–$C067)

Bit 7 of the read byte reflects the selected input signal:

| Address | Input         | Description                            |
|---------|---------------|----------------------------------------|
| $C060   | `cassette_in` | Cassette data input                    |
| $C061   | `btn0`        | Button 0 (open-apple), with override   |
| $C062   | `btn1`        | Button 1 (closed-apple), with override |
| $C063   | `btn2`        | Button 2 (shift-key mod), with override|
| $C064   | `paddle0`     | Paddle 0 timer active                  |
| $C065   | `paddle1`     | Paddle 1 timer active                  |
| $C066   | `paddle2`     | Paddle 2 timer active                  |
| $C067   | `paddle3`     | Paddle 3 timer active                  |

### 6.4 Paddle Trigger ($C070)

| Address   | R/W   | Description                                              |
|-----------|-------|----------------------------------------------------------|
| $C070     | Any   | Trigger all paddle counters: set all active bits to 1,   |
|           |       | load counters from SPI-set values, begin decrementing.   |
| $C070     | Read  | Also returns 0x00 on the data bus (in addition to the trigger). |

> **Reference-hardware match (changed 13 May 2026)**: Triggering now fires on **any access** (read or write) to $C070, matching the original Apple II hardware. The vast majority of programs (including DOS 3.3, ProDOS, Applesoft `PDL()`) read from $C070 to initiate paddle timing; the previous write-only divergence broke those programs.
>
> **Read-only note**: Because almost all software uses a read access (`LDA $C070`), system designers may treat the trigger as effectively read-only. The RTL nonetheless reacts to either direction for completeness.

### 6.5 Communication Channels ($C096–$C0D7)

Four bidirectional byte channels. Each channel has a data register ($C0x6) and a status register ($C0x7).

| Channel | Data Addr | Status Addr | SPI TX Addr | SPI RX Addr |
|---------|-----------|-------------|-------------|-------------|
| 0       | $C096     | $C097       | 0x07        | 0x08        |
| 1       | $C0A6     | $C0A7       | 0x09        | 0x0A        |
| 2       | $C0C6     | $C0C7       | 0x0B        | 0x0C        |
| 3       | $C0D6     | $C0D7       | 0x0D        | 0x0E        |

#### Data Register ($C0x6)

| R/W   | Description                                                    |
|-------|----------------------------------------------------------------|
| Write | Stores byte in `comm_tx_data[ch]`, sets `tx_pending[ch]`.      |
| Read  | Returns `comm_rx_data[ch]`, clears `rx_full[ch]`.              |

#### Status Register ($C0x7)

| Bit | Name         | Description                                                          |
|-----|-------------|----------------------------------------------------------------------|
| 7   | TX Full     | 1 = CPU has written data not yet read by SPI master. Acts as backpressure: while set, further CPU writes to $C0x6 are **silently dropped** by the RTL (see §11.4). |
| 6   | RX Full     | 1 = SPI master has written data not yet read by CPU.                 |
| 5   | TX Overflow | Sticky. 1 = the CPU attempted to write $C0x6 while TX Full was set; the new byte was dropped. Cleared by any CPU read of $C0x7. |
| 4–0 | Reserved    | Read as 0.                                                           |

> Bit 7 is renamed from "TX Pending" to **TX Full** for clarity; the underlying flag (`comm_tx_pending[ch]`) is unchanged but now serves an explicit flow-control role. Software flow-control idiom: `LDA $C0x7 ; BMI wait` before each write to `$C0x6`.

### 6.6 Undecoded Addresses

Any CPU read within the $C0xx space that does not match a decoded address (e.g., $C040–$C05F, $C080–$C095) returns **0x00**. The `onboard_bus_cs` output is only asserted for addresses that match a decoded sub-region; the integrator's bus MUX should account for this when arbitrating between onboard I/O and slot peripherals.

---

## 7. Paddle Timer Operation

### 7.1 Overview

Each paddle channel has:
- An 11-bit **load value** register (set by SPI, persistent).
- An 11-bit **counter** (loaded on trigger, decrements per `cpu_phi`).
- A 1-bit **active flag** (set on trigger, cleared when counter reaches 0).

### 7.2 Timing Sequence

```
$C070 write ──┐
               ▼
pdl_active ────┐───────────────────────────────────────┐─── 0
               │  all paddles active (bit = 1)         │
pdl_counter ───┤  load_val → load_val-1 → ... → 1 → 0 │
               │  (decrements each cpu_phi)             │
               └────────────────────────────────────────┘
```

1. SPI master pre-loads paddle counter values (addresses 0x02–0x05).
2. CPU writes to $C070 → all four `pdl_active` bits set to 1, counters loaded.
3. On each `cpu_phi`, active counters decrement by 1.
4. When a counter reaches 0, its `pdl_active` bit clears.
5. CPU reads $C064–$C067 → bit 7 reflects `pdl_active[0..3]`.

The 11-bit counter range (0–2047) covers the full Apple II paddle timing range.

---

## 8. Button Override Logic

The SPI button override register (address 0x06) uses OR logic with the physical button inputs:

```
eff_btn[n] = btn[n] | btn_override[n]
```

Because the Apple II uses inverted button logic (0 = pressed, 1 = released), an OR override can force a button to appear released but cannot force a physically-released button to appear pressed. This matches the spec requirement for inverted inputs.

---

## 9. Reset Behavior

On `reset_n` assertion (active low):

| Register          | Reset Value | Description                        |
|-------------------|-------------|------------------------------------|
| `kbd_data`        | 7'b0        | No key data                        |
| `kbd_strobe`      | 0           | No key available                   |
| `pdl_load_val[*]` | 11'b0       | Paddle counters unloaded           |
| `pdl_counter[*]`  | 11'b0       | Counters at zero                   |
| `pdl_active`      | 4'b0        | No paddles timing                  |
| `btn_override`    | 3'b0        | No button overrides                |
| `speaker_out`     | 0           | Speaker off                        |
| `cassette_out`    | 0           | Cassette output off                |
| `spi_shift_reg`   | 16'b0       | SPI shift register cleared         |
| `spi_bit_cnt`     | 5'b0        | SPI bit counter cleared            |
| `spi_miso`        | 0           | MISO output low                    |
| `spi_readback`    | 16'b0       | No readback data                   |
| `comm_tx_data[*]` | 8'b0        | No TX data                         |
| `comm_rx_data[*]` | 8'b0        | No RX data                         |
| `comm_tx_pending`  | 4'b0       | No TX pending                      |
| `comm_rx_full`     | 4'b0       | No RX data available               |

---

## 10. Design Notes

1. **SPI clock rate**: The SPI clock must be slower than `clk/4` to guarantee reliable edge detection through the 3-stage synchronizer.

2. **Expandability**: SPI addresses 0x10–0x1F are reserved. New peripherals can be added by extending the `spi_frame_valid` decode without modifying existing logic.

3. **Paddle precision**: The 11-bit counter provides 2048 discrete positions, matching the Apple II's ~3 ms maximum paddle timing at 1 MHz CPU clock.

4. **No CPU data bus contention**: `cpu_dout` only drives meaningful data when `cs_onboard_io` is asserted and `cpu_rw` is high (read). The integrator is responsible for bus muxing.

5. **Keyboard strobe priority**: ✅ **FIXED** — If the SPI master writes a new key code in the same cycle that the CPU clears the strobe, the SPI write wins (new key not lost). In `onboard_io.v`, the CPU strobe-clear NBA appears first in the always block and the SPI strobe-set NBA appears last; per Verilog nonblocking-assignment semantics the **last** NBA wins, so the **SPI set wins** as intended. As an additional defense, the SPI master handshake protocol only sends a new keycode after confirming `kbd_strobe == 0` (SPI address 0x01), further eliminating the common-case collision window.

6. **Comm channel collision priority**: Within the same clock cycle, the priority for TX path is CPU set > SPI clear (new CPU data is not lost). For RX path, SPI set > CPU clear (new SPI data is not lost). This is enforced via nonblocking assignment ordering within the same always block — the higher-priority assignment appears later and thus its NBA wins.

---

## 11. Communication Channel Protocol (Addendum #1)

### 11.1 TX Path (CPU → SPI Master)

```
CPU writes $C0x6 ──► comm_tx_data[ch] loaded, tx_pending[ch] = 1
                     ▼
SPI master reads 0x07/09/0B/0D ──► tx_pending[ch] = 0
                     ▼
Next SPI frame MISO ──► comm_tx_data[ch] byte in bits [7:0]
```

1. CPU writes a byte to $C0x6 → `comm_tx_data[ch]` loaded, `tx_pending[ch]` set.
2. SPI master polls status (0x0F or default MISO) → sees `tx_pending[ch]` = 1.
3. SPI master sends frame to read address (0x07/09/0B/0D) → `tx_pending[ch]` cleared, `spi_readback` loaded with `comm_tx_data[ch]`.
4. On the **next** SPI frame, MISO shifts out the data byte.

### 11.2 RX Path (SPI Master → CPU)

```
SPI master writes 0x08/0A/0C/0E ──► comm_rx_data[ch] loaded, rx_full[ch] = 1
                     ▼
CPU reads $C0x6 ──► returns comm_rx_data[ch], rx_full[ch] = 0
```

1. SPI master sends frame to write address (0x08/0A/0C/0E) with data byte → `comm_rx_data[ch]` loaded, `rx_full[ch]` set.
2. CPU reads status at $C0x7 → bit 6 shows `rx_full[ch]` = 1.
3. CPU reads $C0x6 → gets `comm_rx_data[ch]`, `rx_full[ch]` cleared.

### 11.3 Aggregated Status Register (SPI Address 0x0F)

Provides all channel flags in one byte, readable by the SPI master via the default MISO readback or by sending a frame to address 0x0F.

| Bit | Flag                | Source              |
|-----|---------------------|---------------------|
| 7   | Ch0 TX Pending      | `comm_tx_pending[0]`|
| 6   | Ch0 RX Full         | `comm_rx_full[0]`   |
| 5   | Ch1 TX Pending      | `comm_tx_pending[1]`|
| 4   | Ch1 RX Full         | `comm_rx_full[1]`   |
| 3   | Ch2 TX Pending      | `comm_tx_pending[2]`|
| 2   | Ch2 RX Full         | `comm_rx_full[2]`   |
| 1   | Ch3 TX Pending      | `comm_tx_pending[3]`|
| 0   | Ch3 RX Full         | `comm_rx_full[3]`   |

### 11.4 TX Backpressure & Overflow (added 13 May 2026)

When the CPU writes to `$C0x6` while `comm_tx_pending[ch] == 1` (i.e. the SPI master has not yet consumed the previous byte), the RTL **silently drops the new byte** and sets a sticky `comm_tx_overflow[ch]` flag:

```
CPU writes $C0x6 ──┐
                   │ if !tx_pending[ch]:   accept (data, tx_pending<=1)
                   └ if  tx_pending[ch]:   drop;   tx_overflow[ch] <= 1
```

The overflow flag is visible at `$C0x7` bit 5 (per §6.5) and is cleared by any CPU read of `$C0x7`. This provides robust software-side flow control:

```asm
        LDA  $C097          ; read status
        BMI  WAIT_TX        ; bit 7 = TX Full → spin
        AND  #$20           ; bit 5 = TX Overflow
        BNE  HANDLE_ERR     ; previous transmission was lost
        ; safe to write next byte
        STA  $C096
```

Priority within a single `cpu_phi` cycle when CPU write and SPI read collide on the same channel: the **CPU write wins on the data and `tx_pending` set**, just as before — the new value is captured, no overflow is raised, and the SPI read becomes a snapshot of the just-loaded byte (acceptable per §11.1 because the SPI master will receive the latest byte on the next frame).

---

## 12. Known Issues & Action Items

| # | Severity | Description | Resolution |
|---|----------|-------------|------------|
| 1 | ~~**Critical**~~ **Fixed** | Keyboard strobe priority was inverted in RTL (CPU clear was winning instead of SPI set). See §10 note 5. | ✅ NBA order swapped in `kbd_strobe` always block: CPU clear first, SPI set last. SPI set now wins on collision. |
| 2 | ~~Minor~~ **Fixed** | Paddle trigger was write-only ($C070); Apple II hardware triggers on any access. | ✅ 13 May 2026 — RTL now triggers on any access (read or write). See §6.4. |
| 3 | Info | SPI addresses 0x12–0x1F reserved but no expansion protocol defined. | Define expansion handshake before using. |
| 4 | Info | Slot-6 boot ROM (`$C600`–`$C6FF`, the canonical Wozniak Disk II PROM) is sourced by `apple2_memory` via the slot-ROM region. This module handles only the DEVSEL switches `$C0E0`–`$C0EF`. | Resolved by design — no action required in this module. |
| 5 | ~~Minor~~ **Fixed** | Comm-channel TX path lacked backpressure: CPU could overwrite `comm_tx_data[ch]` if it wrote a new byte before the SPI master consumed the previous one. | ✅ 13 May 2026 — RTL silently drops CPU writes to $C0x6 when `tx_pending[ch] == 1` and raises a sticky `tx_overflow[ch]` flag visible at $C0x7 bit 5 (cleared by any CPU read of $C0x7). See §11.4. |
| 6 | Info | RX-overrun path has no flag: an SPI write to a full RX slot silently overwrites the unread byte. The SPI master is the only party with global ordering knowledge, so it is responsible for not overrunning the CPU. | Open — future. Add an `rx_overrun` sticky if needed by an SPI protocol layer. |

---

## 13. Verification Considerations

### 13.1 Key Scenarios to Test

1. **Keyboard strobe lifecycle**: SPI key write → CPU read $C00x → CPU write $C01x → verify strobe cleared → SPI re-read confirms consumed.
2. **Keyboard strobe collision**: Simultaneous SPI key write and CPU strobe clear in same cycle — verify intended priority once RTL is fixed.
3. **Paddle full range**: Load max counter (2047), trigger $C070, verify bit 7 stays high for exactly 2048 `cpu_phi` cycles.
4. **Paddle zero load**: Load counter = 0, trigger — verify `pdl_active` sets then immediately clears on next `cpu_phi`.
5. **SPI partial frame**: Clock fewer than 16 bits, deassert CS — verify no state change.
6. **Comm channel TX collision**: CPU writes $C096 in same cycle as SPI reads 0x07 — verify CPU data is not lost.
7. **Comm channel RX collision**: SPI writes 0x08 in same cycle as CPU reads $C096 — verify new SPI data is not lost.
8. **SPI clock rate boundary**: Run SPI at `clk/4` — verify no metastability artifacts in simulation.
9. **Reset**: Assert reset_n during active SPI transaction — verify clean recovery.

### 13.2 Coverage Targets

- All SPI address decode paths (0x00–0x0F, plus at least one reserved address).
- All CPU address decode paths ($C00x through $C0Dx).
- All `comm_agg_status` bit combinations for MISO default readback.
- Button override combinations (all 8 states of 3-bit register).

---

## 14. Future Improvements & Refactoring Notes

1. ~~**Fix keyboard strobe priority** (Issue #1 above) — single-line RTL fix, high priority.~~ ✅ Fixed — NBA ordering corrected in `rtl/onboard_io.v`.
2. ~~**Paddle trigger mode**: Consider matching Apple II any-access behavior.~~ ✅ Done 13 May 2026.
3. **SPI error signaling**: Add an optional error flag or counter for discarded partial frames (useful for debugging noisy SPI buses).
4. **Interrupt support**: The comm channels currently rely on polling. Adding an active-low interrupt output (wire-OR of all `rx_full` bits, or configurable mask) would enable interrupt-driven I/O for the CPU.
5. ~~**Channel flow control**~~ ✅ Done 13 May 2026 — see §11.4. Future enhancement could surface the RX-overrun sticky as well (Issue #6).
6. **Annunciator outputs**: The real Apple II has 4 annunciator outputs ($C058–$C05F) currently not decoded by this module. Future expansion could claim those addresses.
7. ~~**Module partitioning**~~ ✅ Phases A–C complete. Sub-modules live in `rtl/onboard_io/`. Phase D (per-sub-module unit testbenches) — to be defined at a later stage.
8. ~~**Disk II boot PROM**~~ The slot-6 boot PROM (`$C600`–`$C6FF`) is provided by `apple2_memory` via the slot-ROM region — no action required in this module.
9. **Disk II write enable**: §16 currently models the read path fully; the write path is wired but the SPI master must consume `comm_disk_tx_pending` and write back to the `.dsk` image. Confirm round-trip before declaring the write path production-ready.

---

## 15. Module Partitioning (added 13 May 2026)

### 15.1 Motivation

The current single-file `onboard_io.v` (~415 lines) co-locates eight unrelated state machines. As the disk block (§16) grows the module by another ~300 lines, the file becomes hard to test in isolation, and the lint / synthesis report mixes signals from logically separate subsystems.

The plan below splits `onboard_io` into clean **sub-modules under `rtl/onboard_io/`**, with `onboard_io.v` itself reduced to a thin top-level that instantiates the children and wires them to the CPU and SPI buses. Each sub-module exposes a small, simulator-friendly interface and can be unit-tested with its own testbench.

### 15.2 Target File Layout

```
rtl/
├── onboard_io.v                # top-level wrapper (this module's existing port list, unchanged)
└── onboard_io/
    ├── io_spi_slave.v          # SPI CDC + 16-bit shift register + frame latch + MISO readback
    ├── io_addr_decode.v        # CPU $C0xx sub-region decode + onboard_bus_cs aggregator
    ├── io_keyboard.v           # kbd_data / kbd_strobe
    ├── io_paddles.v            # 4 × 11-bit paddle counter
    ├── io_buttons.v            # Button override + cassette-in / paddle input MUX
    ├── io_audio_cass.v         # Speaker + cassette toggle
    ├── io_comm_channels.v      # 4 × bidir comm channel with backpressure
    └── io_disk_ii.v            # Disk II controller block (see §16)
```

### 15.3 Sub-Module Responsibilities and Interfaces

| Sub-module          | Inputs (summary)                                               | Outputs (summary)                                                     | Notes |
|---------------------|----------------------------------------------------------------|-----------------------------------------------------------------------|-------|
| `io_spi_slave`      | `clk`, `reset_n`, `spi_sck`, `spi_mosi`, `spi_cs_n`, `spi_readback[15:0]` | `spi_miso`, `spi_frame_valid`, `spi_addr[4:0]`, `spi_data[10:0]` | Pure SPI plumbing. No knowledge of register semantics. Children present `spi_readback`/`spi_frame_valid` upward. |
| `io_addr_decode`    | `cs_onboard_io`, `cpu_addr[7:0]`, `cpu_rw`                     | `addr_*` strobes (one per sub-region), `onboard_bus_cs`, `comm_ch_sel[1:0]` | Combinational. |
| `io_keyboard`       | `clk`, `reset_n`, `cpu_phi`, `addr_kbd_clr`, `cpu_rw`, `spi_frame_valid`, `spi_addr`, `spi_data` | `kbd_data[6:0]`, `kbd_strobe` | NBA-priority pattern from §10 note 5. |
| `io_paddles`        | `clk`, `reset_n`, `cpu_phi`, `addr_pdl_trig`, `spi_frame_valid`, `spi_addr`, `spi_data` | `pdl_active[3:0]` | Any-access trigger (§6.4). |
| `io_buttons`        | `clk`, `reset_n`, `spi_frame_valid`, `spi_addr`, `spi_data`, `btn0/1/2`, `cassette_in`, `pdl_active[3:0]`, `addr_input`, `cpu_addr[2:0]` | `input_mux_dout[7:0]` (combinational byte for $C060–$C067) | Owns the input-MUX byte. |
| `io_audio_cass`     | `clk`, `reset_n`, `cpu_phi`, `addr_cass`, `addr_spkr`          | `speaker_out`, `cassette_out` | Toggles on any access. |
| `io_comm_channels`  | `clk`, `reset_n`, `cpu_phi`, `addr_comm_data`, `addr_comm_stat`, `cpu_rw`, `cpu_din`, `comm_ch_sel`, `spi_frame_valid`, `spi_addr`, `spi_data` | `comm_data_dout[7:0]`, `comm_stat_dout[7:0]`, `comm_tx_data[0..3]`, `comm_agg_status[7:0]` | Implements §11 protocol + §11.4 backpressure. |
| `io_disk_ii`        | `clk`, `reset_n`, `cpu_phi`, `cs_onboard_io`, `cpu_addr[7:0]`, `cpu_din`, `cpu_rw`, `spi_frame_valid`, `spi_addr`, `spi_data` | `disk_dout[7:0]`, `disk_bus_cs`, `disk_status[10:0]`, `disk_tx_data[7:0]`, `disk_tx_pending`, `disk_rx_consumed` | See §16. |

### 15.4 Top-Level Wiring (`onboard_io.v`)

The top-level wrapper:

1. Instantiates `io_addr_decode` and routes its strobes to every consumer.
2. Instantiates `io_spi_slave` and broadcasts `spi_frame_valid` / `spi_addr` / `spi_data` to every register-bearing child.
3. Builds `spi_readback` as a one-hot mux over child-contributed read-back sources:
   ```
   spi_readback = (spi_addr==0x07) ? {8'b0, comm_tx_data[0]} :
                  (spi_addr==0x09) ? {8'b0, comm_tx_data[1]} :
                  (spi_addr==0x0B) ? {8'b0, comm_tx_data[2]} :
                  (spi_addr==0x0D) ? {8'b0, comm_tx_data[3]} :
                  (spi_addr==0x10) ? {5'b0, disk_status}       :
                  (spi_addr==0x11) ? {8'b0, disk_tx_data}      :
                                     {5'b0, kbd_strobe, 2'b0, comm_agg_status};
   ```
   loaded into the SPI TX register on frame completion as today.
4. Builds `cpu_dout` as a one-hot mux over child read data, qualified by their own sub-region strobes:
   ```
   cpu_dout = addr_ss_kbd_data || addr_ss_kbd_strb ? kbd_dout       :
              addr_ss_input                        ? input_mux_dout :
              addr_comm_data                       ? comm_data_dout :
              addr_comm_stat                       ? comm_stat_dout :
              disk_bus_cs                          ? disk_dout      :
                                                     8'h00;
   ```
5. Aggregates `onboard_bus_cs` = OR of all sub-block bus_cs strobes.

This preserves the existing port list of `onboard_io` exactly; **no apple2_top change is required** beyond adding the new sub-module files to the build manifest.

### 15.5 Implementation Order

The partitioning is staged to keep the regression risk low:

1. **Phase A** — ✅ Land the disk block as a sub-module `io_disk_ii.v` and instantiate it from the existing monolithic `onboard_io.v`.
2. **Phase B** — ✅ Extract `io_spi_slave.v` and `io_addr_decode.v` (lowest-risk: pure plumbing).
3. **Phase C** — ✅ Extract the per-feature sub-modules (`io_keyboard`, `io_paddles`, `io_buttons`, `io_audio_cass`, `io_comm_channels`). `rtl/onboard_io.v` is now a thin wrapper.
4. **Phase D** — Per-sub-module unit testbenches. To be defined at a later stage.

---

## 16. Disk II Controller Block (`io_disk_ii`) — added 13 May 2026

### 16.1 Scope & Architecture

The block is a thin RTL bridge between the slot-6 DEVSEL switches (`$C0E0`–`$C0EF`) and two SPI-slave registers (`0x10` read-only status, `0x11` R/W data). It does **not** perform any GCR encoding/decoding, sector-mark recognition, or self-sync generation — that is the SPI master's responsibility, per [apple2-disk-ii-reference.md](../docs_architecture/apple2-disk-ii-reference.md).

```
              ┌────────────────────────── io_disk_ii ───────────────────────────┐
  $C0E0-$C0E7 │ Stepper decode ──► curr_phase[6:0] (0..79) ──► curr_track[5:0]  │
              │                                                                 │
  $C0E8/$C0E9 │ Motor latch ─────► motor_on                                     │
  $C0EA/$C0EB │ Drive latch ─────► drive_sel                                    │
  $C0EE/$C0EF │ Mode latch ──────► write_mode                                   │
              │                                                                 │
  $C0EC R     │ Disk-read latch ► cpu_dout = disk_rx_data; set cpu_rx_consumed  │
  $C0EC W     │ (writing in WR mode: load disk_tx_data, set cpu_tx_pending)    │
  $C0ED R     │ Status byte (bit 7 = write-protect; tied to 0 here)            │
  $C0ED W     │ Load latch (disk_tx_data); set cpu_tx_pending if in write mode  │
              │                                                                 │
  SPI 0x10 RO │ {tx_pending, rx_consumed, write_mode, drive_sel, motor_on, track[5:0]} │
  SPI 0x11 R  │ Returns disk_tx_data; clears cpu_tx_pending                     │
  SPI 0x11 W  │ Loads disk_rx_data; clears cpu_rx_consumed                      │
              └─────────────────────────────────────────────────────────────────┘
```

The block consumes exactly one `cpu_phi` per CPU access (the standard pulse used elsewhere in `onboard_io`).

### 16.2 CPU Address Map (Slot 6)

All addresses below assert `disk_bus_cs` and add their decode to `onboard_bus_cs`.

| Address  | R/W | Effect on internal state                                                                            | `cpu_dout` returned                          |
|----------|-----|-----------------------------------------------------------------------------------------------------|----------------------------------------------|
| `$C0E0`  | any | `step_phase[0] <= 0`; run stepper-update logic                                                       | `8'h00`                                      |
| `$C0E1`  | any | `step_phase[0] <= 1`; run stepper-update logic                                                       | `8'h00`                                      |
| `$C0E2`  | any | `step_phase[1] <= 0`; run stepper-update logic                                                       | `8'h00`                                      |
| `$C0E3`  | any | `step_phase[1] <= 1`; run stepper-update logic                                                       | `8'h00`                                      |
| `$C0E4`  | any | `step_phase[2] <= 0`; run stepper-update logic                                                       | `8'h00`                                      |
| `$C0E5`  | any | `step_phase[2] <= 1`; run stepper-update logic                                                       | `8'h00`                                      |
| `$C0E6`  | any | `step_phase[3] <= 0`; run stepper-update logic                                                       | `8'h00`                                      |
| `$C0E7`  | any | `step_phase[3] <= 1`; run stepper-update logic                                                       | `8'h00`                                      |
| `$C0E8`  | any | `motor_on <= 0`                                                                                      | `8'h00`                                      |
| `$C0E9`  | any | `motor_on <= 1`                                                                                      | `8'h00`                                      |
| `$C0EA`  | any | `drive_sel <= 0` (drive 1)                                                                           | `8'h00`                                      |
| `$C0EB`  | any | `drive_sel <= 1` (drive 2)                                                                           | `8'h00`                                      |
| `$C0EC`  | R   | `cpu_rx_consumed <= 1` (sticky until SPI 0x11 W clears)                                              | `disk_rx_data` (the byte SPI most recently wrote) |
| `$C0EC`  | W   | If `write_mode`: `disk_tx_data <= cpu_din`, `cpu_tx_pending <= 1`. If `!write_mode`: no effect.       | (write — n/a)                                |
| `$C0ED`  | R   | No state change                                                                                      | `8'h00` (write-protect bit 7 reserved = 0)   |
| `$C0ED`  | W   | `disk_tx_data <= cpu_din`; if `write_mode`: `cpu_tx_pending <= 1`. (Pure latch in read mode.)        | (write — n/a)                                |
| `$C0EE`  | any | `write_mode <= 0`                                                                                    | `8'h00`                                      |
| `$C0EF`  | any | `write_mode <= 1`                                                                                    | `8'h00`                                      |

**Notes on read-mode behavior of `$C0EC`**: Real Disk II returns the shifter MSB; software polls `BPL` to wait for a byte. Here, the SPI master is expected to provide each next nibble through SPI 0x11 W at a rate ≥ the software's poll loop (32 µs per byte at 1 MHz — see [apple2-disk-ii-reference.md §5](../docs_architecture/apple2-disk-ii-reference.md#5-software-data-rate)). The byte returned to the CPU always has bit 7 set if the SPI master has loaded a valid disk byte (the alphabet in §3.2 of that reference always has bit 7 = 1); otherwise the CPU reads stale data, which is acceptable because RWTS validates address marks downstream.

The block does **not** generate self-sync or random bytes for the `$C0EE`/`$C0EF` read paths; it simply returns 0. RWTS does not rely on those reads for framing.

### 16.3 SPI 0x10 — Disk Status (Read-Only Snapshot)

Returned on the next SPI MISO frame following any frame addressed to `0x10`. (Per existing §4.4 mechanism: `spi_readback` is loaded on `spi_frame_valid` and shifted out on the next CS-asserted frame.)

| Bit | Name              | Meaning                                                                  |
|-----|-------------------|--------------------------------------------------------------------------|
| 10  | `cpu_tx_pending`  | 1 = CPU wrote a byte (via `$C0EC` write or `$C0ED` write in WR mode) that the SPI master has not yet consumed. |
| 9   | `cpu_rx_consumed` | 1 = CPU read `$C0EC` since the SPI master last wrote `0x11`. The master must provide the next byte. |
| 8   | `write_mode`      | 0 = read mode; 1 = write mode (latest `$C0EE`/`$C0EF`).                  |
| 7   | `drive_sel`       | 0 = drive 1; 1 = drive 2 (latest `$C0EA`/`$C0EB`).                       |
| 6   | `motor_on`        | 0 = motor off; 1 = motor on.                                             |
| 5–0 | `curr_track[5:0]` | Current head track (0..34); equals `curr_phase >> 1`.                    |

`curr_phase[6:0]` (range 0..79) is the internal half-track position. Only its upper 6 bits are exposed because real Disk II software addresses tracks 0–34. Quarter-track / half-track copy-protection schemes that need finer position are unsupported in this revision and tracked as a future item.

### 16.4 SPI 0x11 — Disk Data (R/W)

| SPI op            | Action                                                                                                |
|-------------------|-------------------------------------------------------------------------------------------------------|
| Read (0x11 frame, MISO returns) | `MISO <= {8'b0, disk_tx_data}`; `cpu_tx_pending <= 0`. The master receives the latest CPU-written byte and acknowledges it. |
| Write (0x11 frame, MOSI provides D[7:0]) | `disk_rx_data <= spi_data[7:0]`; `cpu_rx_consumed <= 0`. The master delivers the next nibble for CPU read of `$C0EC`. |

Only `D[7:0]` of the 11-bit SPI data field is used; `D[10:8]` are ignored.

### 16.5 Stepper Logic

Identical to the C reference in `disc_drive.c::DiskControlStepper`:

```
phase     = (cpu_addr[2:1]);           // 0..3
phase_bit = (1 << phase);
if (cpu_addr[0]) step_phase |= phase_bit;
else             step_phase &= ~phase_bit;

if ((step_phase & (1 << curr_phase[1:0])) == 0) begin
    if (step_phase & (1 << ((curr_phase[1:0] + 1) & 3))) dir = +1;
    else if (step_phase & (1 << ((curr_phase[1:0] + 3) & 3))) dir = -1;
    else dir = 0;
end else dir = 0;

curr_phase <= saturate(curr_phase + dir, 0, 79);
```

`curr_phase` is a 7-bit register; saturation is implemented as an explicit clamp before the NBA.

### 16.6 Reset Behavior

| Signal              | Reset value | Notes                                |
|---------------------|-------------|--------------------------------------|
| `step_phase[3:0]`   | `4'b0`      | All magnets off                      |
| `curr_phase[6:0]`   | `7'b0`      | Head parked at track 0               |
| `motor_on`          | `1'b0`      | Motor off                            |
| `drive_sel`         | `1'b0`      | Drive 1 selected                     |
| `write_mode`        | `1'b0`      | Read mode                            |
| `disk_tx_data[7:0]` | `8'b0`      | —                                    |
| `disk_rx_data[7:0]` | `8'b0`      | —                                    |
| `cpu_tx_pending`    | `1'b0`      | —                                    |
| `cpu_rx_consumed`   | `1'b1`      | Forces the SPI master to load the first byte before the CPU starts reading. |

### 16.7 Collision Priorities

Within the same `clk` cycle:

| Path        | Higher priority (last NBA) | Rationale                                                  |
|-------------|----------------------------|------------------------------------------------------------|
| `cpu_tx_pending` set / SPI 0x11 R clear | CPU set wins | Mirrors comm-channel §11.1 (CPU data is never silently dropped). |
| `cpu_rx_consumed` set / SPI 0x11 W clear | SPI clear wins | The master always wants to feed a fresh byte (mirrors comm-channel §11.2). |
| Two phase-strobe addresses on the same `cpu_phi` | Impossible — only one bus cycle per `cpu_phi`. | — |

### 16.8 SPI-Master Responsibilities

The SPI master is the only party that knows the nibblised track image. It must:

1. Poll SPI `0x10` at least once every CPU bus cycle (one read every ~32 µs while a disk read is in progress) to track stepper, motor, and consumption state.
2. On `cpu_rx_consumed == 1`, send SPI `0x11 W` with the next nibble at the current `curr_track`/`drive_sel` position before the CPU reaches its next poll iteration.
3. On `cpu_tx_pending == 1` while `write_mode == 1`, send SPI `0x11 R` to fetch the CPU-written byte, then merge it into the cached track image (and eventually re-encode the `.dsk` image on motor-off).
4. Apply the `.dsk` vs `.po` interleave per §4.1 of the architecture reference when materialising track data.
5. Throttle / pre-fetch to maintain ≥ 250 kbit/s effective nibble rate (one byte / 32 µs); see §5 of the architecture reference.

### 16.9 Open Items

| # | Description |
|---|-------------|
| D1 | ~~Slot-6 boot PROM~~ — provided by `apple2_memory` slot-ROM region. Resolved. |
| D2 | Quarter-track / half-track support for copy-protected media — current implementation reports only `curr_phase[6:1]` (full tracks). |
| D3 | Write-back round-trip — the design models the path but has not been validated end-to-end against a `.dsk` round-trip. |
| D4 | Optional: expose `curr_phase[6:0]` (full 7-bit half-track) on a future SPI status address (e.g. 0x12). |
| D5 | Optional: write-protect bit at `$C0ED` bit 7 is currently tied to 0. A future enhancement could expose a "write-protected" override via a new SPI 0x12-range register. |

### 16.10 Verification Scenarios

1. Step 35 tracks outward from track 0 by issuing the canonical phase-pulse sequence (`$C0E1 → $C0E3 → $C0E2 → $C0E5 → $C0E4 → …`); verify `curr_track` advances each pair of pulses and saturates at 34.
2. Step back to track 0; verify saturation at 0 (no underflow).
3. Motor on → off → on transitions reflected in `0x10` bit 6.
4. Drive 1 / drive 2 select reflected in `0x10` bit 7.
5. Read path: SPI writes 0x11 with `$D5` → CPU reads `$C0EC` and gets `$D5`; `0x10` bit 9 toggles 0 → 1.
6. Write path: CPU enters write mode (`LDA $C0EF`), writes a byte to `$C0ED`, then reads `$C0EC` to commit; verify `0x10` bit 10 toggles 0 → 1 and SPI read of `0x11` returns the byte and clears bit 10.
7. Collision: CPU reads `$C0EC` in the same `cpu_phi` as SPI writes `0x11` — verify SPI write wins (new data present, `cpu_rx_consumed == 0`).
8. Reset asserted mid-stream: verify all latches return to §16.6 values and `cpu_rx_consumed == 1` (master must reload).

