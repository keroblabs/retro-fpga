# Cyclone IV PRAM Verification Model

[pram.v](pram.v) is the Verilator behavioral replacement for the project's
Cyclone IV embedded memory. It matches the supplied equivalent RTL: one shared
clock, a full-word write port, and an independent synchronous read port.
The default capacity is 256 words of 8 bits.

## Configuration

Geometry is selected at elaboration, not changed while the FPGA is running.
Read/write enables, addresses, and data can change every clock.
Runtime allocation, bank selection, cache policy, and buffer ownership belong
in the consumer; this block does not implement an allocator or a clock crossing.

| Parameter | Default | Meaning |
|---|---|---|
| `DATA_WIDTH` | 8 | Bits per word; any positive width, including tags or single bits |
| `DEPTH` | 256 | Number of words; positive, not necessarily a power of two |
| `ADDR_WIDTH` | `max(1, clog2(DEPTH))` | Word-address width; may be wider, but not narrower |

Every write replaces the complete `DATA_WIDTH`-bit word. There are no byte or
lane enables. The ports, in order, are `clock`, `data`, `rdaddress`, `rden`,
`wraddress`, `wren`, and `q`; there are no reset or read-valid ports.
Addresses count words, not bytes; a consumer converts byte addresses explicitly.
Use valid geometry and addresses in `0 .. DEPTH-1` for enabled accesses. The
model directly indexes the array; it has no parameter checks, bounds guards,
address slicing, or initialization option.

## Timing

- Inputs are sampled on each rising edge of `clock`. Both ports can operate together.
- With `wren` high, the complete addressed word is written from `data`.
- With `rden` high, `q` updates immediately after that
  edge. A downstream sequential consumer sees that response at the next edge;
  there is no additional request or response handshake.
- With `rden` low, `q` holds its previous value.
- In the supplied RTL, a simultaneous read/write to the same word returns the
  **old complete word** (read-first). A later read sees the update.
- Out-of-range accesses are outside the contract; no ignored-write or held-read
  behavior is guaranteed.
- Neither memory nor `q` is initialized. Unwritten words and the initial value
  of `q` are unspecified. Verilator's default two-state startup values must not
  be treated as guaranteed FPGA power-on contents.
- There is no runtime reset or clear operation. Consumers manage their own
  validity state and gate `rden`/`wren` during reset as needed.

This model matches the supplied RTL, not every possible Cyclone IV memory-IP
configuration. Match the FPGA implementation's widths, clock/read enables,
read latency, and mixed-port read-during-write behavior to this contract.
Select only one implementation of `pram` in each build: the behavioral source
for Verilator or the corresponding FPGA memory implementation. Vendor-IP
configuration, physical RAM mapping, and timing closure require hardware-tool
verification; behavioral simulation alone does not establish them.

## Consumer Examples

A cache with 256 entries, 32-bit data, and 14-bit tags can store tag/data together:

```verilog
pram #(.DATA_WIDTH(46), .DEPTH(256)) cache_words (
  .clock(clk), .data({refill_data, refill_tag}),
  .rdaddress(lookup_index), .rden(lookup_en),
  .wraddress(refill_index), .wren(refill_en),
  .q(lookup_tag_data)
);
```

Keep the cache's resettable validity vector separate, as required by the
[cache architecture](../cache/architecture.md). The cache controller tracks
lookup timing and invalidates entries independently of PRAM contents.

A 2048-word, 32-bit video buffer uses full-word writes:

```verilog
pram #(.DATA_WIDTH(32), .DEPTH(2048)) video_words (
  .clock(clk), .data(pixel_wr_data),
  .rdaddress(scan_rd_addr), .rden(scan_rd_en),
  .wraddress(pixel_wr_addr), .wren(pixel_wr_en),
  .q(scan_rd_data)
);
```

Keep both ports in the same clock domain; use external ownership/CDC logic for
independently clocked producers or displays. Consumers that require initial
contents must write those words explicitly before reading them.

## Verification

```sh
bash verilog/p_memory/tests/run_pram_tests.sh
```

Requires Verilator and a C++20 compiler. Builds use temporary directories.
The runner performs strict Verilog-2005 lint and reference-equivalence simulation across
seven geometries: SCB bytes, cache tag/data, video words, single-bit
storage, one-word storage, packed pixels, and an explicit address width. Each
case compares against the supplied equivalent RTL and an independent scoreboard.
Checks cover the seven-port ordering, every stored address, synchronous read
timing, independent ports, read-first collisions, full-word replacement,
disabled accesses, idle retention, and randomized traffic. All enabled addresses
are valid, and stored words are written before reading; no test relies on
startup values or out-of-range behavior.
