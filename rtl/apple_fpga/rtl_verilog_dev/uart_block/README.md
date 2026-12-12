# UART Block

`uart_block` provides independent 8-N-1 transmit and receive channels, an
8-bit register bus, a programmable 16-bit baud divisor, and separate TX/RX
interrupt outputs. Serial data is sent least-significant bit first.

## Ports and bus timing

| Port | Description |
|------|-------------|
| `clk_i` | System clock for all logic |
| `reset_i` | Active-low, synchronous reset |
| `addr_i[7:0]` | Register address, including the slot nibble and block offset |
| `wdata_i[7:0]` | Write data |
| `rdata_o[7:0]` | Registered read data |
| `cs_i` | Active-high chip select |
| `rw_i` | 1 = read, 0 = write |
| `uart_rx_irq_o` | RX-full interrupt, qualified by RX IRQ enable |
| `uart_tx_irq_o` | TX-complete interrupt, qualified by TX IRQ enable |
| `uart_tx_clock_o`, `uart_rx_clock_o` | Internal baud timing outputs |
| `uart_rx_pin_i` | Asynchronous serial input; synchronized inside `uart_rx` |
| `uart_tx_pin_o` | Serial output; high while idle and during reset |

The first rising clock edge with `cs_i` high accepts one access. Keep the
address, direction, and write data stable through that edge. For a read,
`rdata_o` is valid after that edge and holds its value until another read or
reset. This includes DATA reads: the returned byte is captured and acknowledged
on the same edge. Reading an empty DATA register returns its previous byte.

Holding `cs_i` high does not repeat an access. Deassert it for at least one
rising clock edge before starting the next access. A held DATA read retains its
original snapshot and does not acknowledge bytes that arrive later.

## Register map

Each instance decodes one four-byte window within a slot's 16-byte DEVSEL
space. The parameters select that window:

| Parameter | Width | Default | Address bits | Meaning |
|-----------|-------|---------|--------------|---------|
| `ADDRESS_MAP` | 4 bits | `4'hA` | 7:4 | Slot address nibble; the default selects slot 2 |
| `OFFSET_MAP` | 2 bits | `2'h0` | 3:2 | Four-byte window within the slot, numbered 0 through 3 |

The low two bits select the register within the window:

```text
addr_i[7:0] = { ADDRESS_MAP, OFFSET_MAP, register_index[1:0] }
base_address = (ADDRESS_MAP << 4) | (OFFSET_MAP << 2)
register_address = base_address + register_index
```

`OFFSET_MAP` counts four-byte windows, rather than individual bytes. Up to four
UART instances can share a slot by using the same `ADDRESS_MAP` and distinct
`OFFSET_MAP` values:

| `OFFSET_MAP` | CONTROL | BAUD_L | BAUD_H | DATA |
|--------------|---------|--------|--------|------|
| `2'h0` | `0xA0` | `0xA1` | `0xA2` | `0xA3` |
| `2'h1` | `0xA4` | `0xA5` | `0xA6` | `0xA7` |
| `2'h2` | `0xA8` | `0xA9` | `0xAA` | `0xAB` |
| `2'h3` | `0xAC` | `0xAD` | `0xAE` | `0xAF` |

The table uses `ADDRESS_MAP = 4'hA`; other slots change the high nibble. Both
parameters must match for an access to affect an instance's registers. The
default parameters retain the `0xA0` through `0xA3` register window:

| Register index | Default address | Register | Read | Write |
|----------------|-----------------|----------|------|-------|
| 0 | `0xA0` | CONTROL | Status and enables; acknowledge TX completion | Update enable bits |
| 1 | `0xA1` | BAUD_L | Divisor bits 7:0 | Set divisor bits 7:0 |
| 2 | `0xA2` | BAUD_H | Divisor bits 15:8 | Set divisor bits 15:8 |
| 3 | `0xA3` | DATA | Capture and acknowledge RX byte | Request TX byte if TX enabled |

Unmapped reads retain the previous read value. There is no TX FIFO: poll
TX-ready before writing DATA. Change the baud divisor only while the channels
are idle, with RX disabled, and program both bytes before enabling reception.

### Multiple blocks in one slot

For example, an instance with `OFFSET_MAP = 2'h0` can occupy `0xA0` through
`0xA3`, while this second instance occupies `0xA4` through `0xA7`:

```verilog
uart_block #(
    .ADDRESS_MAP (4'hA),
    .OFFSET_MAP  (2'h1)
) uart1 (
    .clk_i           (clk),
    .reset_i         (reset_n),
    .addr_i          (uart_addr),
    .wdata_i         (uart_wdata),
    .rdata_o         (uart1_rdata),
    .cs_i            (slot2_cs),
    .rw_i            (uart_rw),
    .uart_rx_irq_o   (uart1_rx_irq),
    .uart_tx_irq_o   (uart1_tx_irq),
    .uart_tx_clock_o (),
    .uart_rx_clock_o (),
    .uart_rx_pin_i   (uart1_rx_pin),
    .uart_tx_pin_o   (uart1_tx_pin)
);
```

Instances may share the bus inputs and slot chip select, with a low chip-select
clock edge between accesses as described above. Multiplex their `rdata_o`
outputs according to the selected window (`addr_i[3:2]`); each output holds its
previous read value outside that instance's mapped window. Keep serial pins
and interrupt outputs connected to their respective instances.

### CONTROL bits

| Bit | Meaning | Access |
|-----|---------|--------|
| 7 | TX-ready: 1 when the transmitter is idle | Read-only |
| 6 | RX-full: 1 when a received byte is pending | Read-only |
| 5 | TX enable | Read/write |
| 4 | RX enable | Read/write |
| 3 | TX IRQ enable | Read/write |
| 2 | RX IRQ enable | Read/write |
| 1:0 | Reserved; read as zero | Writes ignored |

Reset clears the divisor, enables, pending interrupts, receive buffer, read
data, and internal baud timing outputs. The TX pin resets high and CONTROL
reads `0x80` (TX-ready). Program a usable divisor before enabling the channels.

## Serial and interrupt behavior

`uart_tx` holds the start bit low for one bit period, sends eight data bits,
then holds a high stop bit for one bit period. For direct use of this submodule,
assert `tx_req_i` with `tx_byte_i` stable while idle. Deassert the request after
acceptance so that transmission can finish and `tx_busy_o` can clear.
`tx_done_o` remains asserted after completion until `uart_tx_ack_i` is asserted.
At the register interface, a CONTROL read or DATA write acknowledges TX
completion once, on its accepted access edge. Disabling TX prevents new
requests; it does not abort a transmission already in progress.

`uart_rx` uses a two-stage input synchronizer, detects a falling start edge,
checks the start bit near its midpoint, and samples eight data bits and the
stop bit at one-bit intervals. A low stop bit discards the frame without
asserting RX-full. After a break, reception requires a fresh falling edge.

The receiver has one byte of buffering. While RX-full is set, subsequent frames
are discarded and the unread byte is preserved; there is no overrun status.
Software must service the receiver within one frame time to avoid losing
incoming bytes. A DATA read clears RX-full. If a valid frame completes on the
same edge as that read, the old byte is returned and the new byte remains
pending with RX-full set. Reading an empty buffer does not consume a byte that
completes on the same edge.

`uart_rx_irq_o` stays high while RX-full and RX IRQ enable are set.
`uart_tx_irq_o` stays high while TX completion and TX IRQ enable are set.
The baud timing outputs are activity signals, not free-running clocks; the
start bit does not produce a TX timing pulse. All logic runs on `clk_i`.

## Baud rate configuration

Each serial bit lasts `divisor + 1` system clock cycles:

```text
divisor = round(system_clock_freq / baud_rate) - 1
actual_baud = system_clock_freq / (divisor + 1)
```

For a 50 MHz system clock and 115200 baud, use divisor 433 (`0x01B1`),
giving approximately 115207 baud. The divisor must fit in 16 bits; choose a
system clock with enough cycles per bit for asynchronous input sampling.

| Baud rate | Divisor at 50 MHz | BAUD_H | BAUD_L |
|-----------|-------------------|--------|--------|
| 9600 | 5207 | `0x14` | `0x57` |
| 19200 | 2603 | `0x0A` | `0x2B` |
| 38400 | 1301 | `0x05` | `0x15` |
| 57600 | 867 | `0x03` | `0x63` |
| 115200 | 433 | `0x01` | `0xB1` |

## Firmware example

The helpers below perform 8-bit accesses. Set `UART_ADDRESS_MAP` and
`UART_OFFSET_MAP` to match the target instance; the values shown select the
default register window. For the second instance above, set `UART_OFFSET_MAP`
to 1, giving a base address of `0xA4`.

```c
enum {
    UART_ADDRESS_MAP = 0xA,
    UART_OFFSET_MAP  = 0,
    UART_BASE       = (UART_ADDRESS_MAP << 4) | (UART_OFFSET_MAP << 2),
    REG_CONTROL     = UART_BASE + 0,
    REG_BAUD_L      = UART_BASE + 1,
    REG_BAUD_H      = UART_BASE + 2,
    REG_DATA        = UART_BASE + 3
};

// Initialize for 115200 baud at 50 MHz, with interrupts disabled.
uart_write_reg(REG_CONTROL, 0x00);
uart_write_reg(REG_BAUD_L, 0xB1);
uart_write_reg(REG_BAUD_H, 0x01);
uart_write_reg(REG_CONTROL, 0x30); // TX enable | RX enable

// Transmit one byte. CONTROL reads also acknowledge TX completion.
while (!(uart_read_reg(REG_CONTROL) & 0x80)) { }
uart_write_reg(REG_DATA, 'A');

// Receive one byte if available.
if (uart_read_reg(REG_CONTROL) & 0x40) {
    uint8_t data = uart_read_reg(REG_DATA);
    process_byte(data);
}

// Enable RX interrupts while keeping both channels enabled.
uart_write_reg(REG_CONTROL, 0x34);

void uart_rx_irq_handler(void) {
    if (uart_read_reg(REG_CONTROL) & 0x40) {
        process_byte(uart_read_reg(REG_DATA));
    }
}
```

## Verification

Run `bash verilog/uart_block/tests/run_uart_tests.sh` from the repository root.
Set `VERILATOR_BIN` to override the Verilator executable. The runner uses a
temporary build directory and checks Verilog-2005 lint plus directed simulation
of reset, bus timing, receive framing, buffering, interrupt acknowledgment,
baud timing, and loopback at multiple divisors. RTL simulation checks the
synchronized behavior; physical metastability and timing closure require the
FPGA implementation tools and board constraints.
