# Phase-Scheduled SDRAM MMU

## W9825G6KH hardware configuration

The controller drives **two parallel W9825G6KH x16 devices** as one 32-bit
memory. `SD_data[31:0]` transfers one complete word per READ; mode-register
burst length is 1, sequential addressing, with single writes (CAS 2 mode
`13'h0220`, CAS 3 mode `13'h0230`). There is no second read beat.
The MMU and `apple_vga_memory` wrapper expose the same widened pins.

| Pin group | Connection |
|---|---|
| `SD_data[15:0]`, `SD_dqm[1:0]` | First chip DQ[15:0], LDQM/UDQM |
| `SD_data[31:16]`, `SD_dqm[3:2]` | Second chip DQ[15:0], LDQM/UDQM |
| `SD_addr`, `SD_ba`, clock, CKE and command pins | Shared by both chips |

Client reads remain aligned 32-bit words; client writes remain bytes.
`BRIDGE_address[1:0]` selects the write byte and produces DQM `1110`, `1101`,
`1011`, or `0111`. Reads unmask all four lanes and ignore these two address bits.
Byte zero is DQ[7:0]; byte three is DQ[31:24]. Other write lanes retain their data.

The byte address remains 24 bits, exposing 16 MiB of the pair's physical 64 MiB.
The mapping is bank=`address[23:22]`, row=`{2'b00,address[21:11]}`,
column=`address[10:2]`: all 512 columns, all four banks, and 2048 rows per bank.
This changes the physical layout from the previous x16 controller; reload RAM
contents after changing designs. Exposing all 64 MiB requires wider client/cache
addresses and is outside this conversion.

Defaults throughout the controller, MMU and VGA memory wrapper are
`CLOCK_HZ=100_700_000`, `SPEED_GRADE=6`, `CAS_LATENCY=2`.
The grade-6 timing profile conservatively covers -6/-6I/-6J/-6L:
tRCD/tRP=18 ns, tRAS=42 ns, tRC/refresh recovery=60 ns, tWR=2 clocks,
and mode recovery=2 clocks. Time minima retain one guard clock.
Set `CLOCK_HZ` to the actual clock; `50_350_000` is also tested.

**CAS 2 is supported at 100.7 MHz for the confirmed -6 speed grade.**
The [Winbond datasheet, AC timing table, p. 15](https://evelta.com/content/datasheets/153-W9825G6KH-6.pdf#page=15)
specifies tCK >= 7.5 ns for grade 5/6 at CL2; the 100.7 MHz period is
9.930487 ns. Grade 75 requires 10 ns at CL2, so it must use CL3 at 100.7 MHz.
`SPEED_GRADE` accepts 5, 6 or 75 and selects timing defaults and clock limits;
it is passed through the MMU and VGA wrapper. Illegal speed/CAS/frequency
combinations stop simulation. The SDC procedure applies matching checks.

At CL2, tAC(max)=6 ns leaves approximately **3.930 ns** of a clock period
for clock flight, DQ return, FPGA input/setup delay and uncertainty. The test's
0.4 ns clock flight and 0.6 ns DQ return leave approximately 2.930 ns before
FPGA delays. These are simulation delays, not measured board values.
The same-phase forwarded clock samples registered commands on the following
chip edge and captures the read word CL+2 controller periods after READ launch.
Use [sdram_timing.sdc](sdram_timing.sdc) with measured board delays, matching
CAS/speed parameters, and post-route setup/hold checks for both chips.
Simulation does not establish physical timing closure.

`T_REFI_NS=7812` implements 8192 refreshes/64 ms. For a -6J extended-temperature
profile requiring 16 ms refresh, set `T_REFI_NS` to at most 1953; select the
refresh profile from the full fitted part's datasheet and operating temperature.

See the [design and RTL review reference](sdram_mmu_bridge_design.md) for the
complete signal map, internal state, clock-edge timeline, and review checklist.

[sdram_mmu_bridge](sdram_mmu_bridge.v) owns the [SDRAM controller](sdram_block.v)
and schedules one RAM transaction per CPU half-cycle:

| `cpu_phase` | Selected bus | Operation |
|---:|---|---|
| 0 | `video_addr[23:0]` | Read one aligned 32-bit word |
| 1 | CPU address/data/direction | Cached byte read or forwarded byte write |

There are no access-enable inputs: every initialized phase performs its selected
transaction. `cpu_rw` chooses only the CPU operation's direction.

The MMU instantiates two [direct-mapped caches](../cache/direct_mapped_cache.v),
using [pram](../p_memory/pram.v) for independent instruction/data words and tags.
`cpu_m1 = 1` selects instruction reads; `0` selects data reads. Writes always use
the data cache and invalidate the indexed entry in both caches, regardless of
tag or `cpu_m1`, before forwarding their byte to SDRAM exactly once.
`CACHE_INDEX_BITS = 8` gives each cache 256 entries and 1 KiB of data (2 KiB total).
Video bypasses both caches.
CPU hits issue no SDRAM read; they request refresh in the available memory slot.
Both integrated caches use sequential mode (`PARALLEL_READS = 0`).

All logic runs on `posedge clk`. `cpu_phase` is a synchronous level input, not
an RTL clock or a per-system-clock request strobe. Use a phase source in the same
clock domain. An asynchronous physical CPU bus requires a separate timing/CDC
interface; this block does not supply one.

## CPU and video ports

| Signal | Direction | Contract |
|---|---|---|
| `cpu_phase` | Input | 0 selects video; 1 selects CPU |
| `cpu_addr[23:0]` | Input | Bank-selected CPU byte address before the internal MAIN/AUX shuffle |
| `cpu_rw` | Input | 1 reads, 0 writes |
| `cpu_m1` | Input | Active high selects instruction reads; low selects data reads; ignored for writes |
| `cpu_wdata[7:0]` | Input | Byte to write |
| `cpu_rdata[7:0]` | Output | Selected byte from the returned cache word |
| `cpu_rdata_valid` | Output | One system-clock pulse for a completed CPU read |
| `cpu_done` | Output | One system-clock pulse for a completed CPU read or write |
| `video_addr[23:0]` | Input | Physical byte address from the video address generator |
| `video_rdata[31:0]` | Output | Complete aligned four-byte word |
| `video_rdata_valid` | Output | One system-clock pulse for a completed video read |
| `phase_ready` | Output | Current phase has been sampled and its transaction has finished |
| `phase_overrun` | Output | Sticky early-phase, cache-protocol, or unknown-state error; reset clears it |
| `DEBUG_refresh` | Output | SDRAM controller is processing refresh, from command launch through recovery; includes initialization refreshes |
| `DEBUG_active` | Output | SDRAM controller is processing a read/write, from ACTIVATE launch through bank closure and transaction completion |

The CPU address stays 24 bits to cover the exposed 16 MiB SDRAM space. External address-map
logic selects CPU banks, including MAIN versus AUX, before this interface.
ROM, soft switches, I/O, and Apple IIe address-map decisions are not implemented here.
Every high phase enters the CPU cache; excluding or redirecting ROM/I/O cycles requires
a future address-routing layer, not a phase access-enable input.

### CPU address interleave

The MMU instantiates [mmu_addr_shuffle](mmu_addr_shuffle.v) before the CPU cache.
Only the first 128 KiB is shuffled:

```verilog
cpu_physical_addr = (cpu_addr[23:17] == 7'b0000000) ?
   {cpu_addr[23:17], cpu_addr[15:0], ~cpu_addr[16]} : cpu_addr;
```

The first 64 KiB is MAIN and the second is AUX0. AUX1–AUX15 are linear
at 0x020000..0x10FFFF; the rest of the 24-bit backing space stays linear.
An aligned physical word contains `{MAIN+1, AUX+1, MAIN+0, AUX+0}`, from bits
`[31:24]` down to `[7:0]`. One video transaction therefore supplies four seven-bit
pixel groups. CPU reads and writes both use the translated physical address;
cache lookup, invalidation, and saved response-lane selection all use that address.
Video addresses bypass both the shuffle and cache and must already describe the
physical packed layout. The shuffle is combinational and adds no pipeline stage.

Saved physical read offset bits `[1:0]` select the CPU byte: 0 maps to SDRAM word bits `[7:0]`,
1 to `[15:8]`, 2 to `[23:16]`, and 3 to `[31:24]`. Video receives the entire
aligned word in that order, independent of its address's low two bits. Writes
preserve the full translated byte address, so the controller updates only that byte.

## Debug outputs

Both active-high outputs originate in [sdram_block](sdram_block.v) and are
forwarded unchanged by the MMU. They describe controller activity, not client
request acceptance, and are low during reset. They never overlap.

`DEBUG_refresh` is high in `ST_INIT_REFRESH` and `ST_REFRESH_WAIT`. Startup may
hold it continuously high across the initialization refresh train. At runtime,
both cache-hit and timeout refresh assert it when the REFRESH command is
registered and deassert it when recovery finishes. Request-ready is not a busy
indication: it can be high while SDRAM is idle, before refresh has even started.

`DEBUG_active` is high throughout a committed read/write, including row waits,
the data transfer, PRECHARGE, and precharge recovery. Queued requests, idle,
initialization, and refresh do not assert it. A CPU cache hit returns valid data
with this pin low, even if `DEBUG_refresh` is high. A miss/write or video read
must produce an active window before completion. No abort is implemented.

These are system-clock-domain status outputs: command launch precedes the
physical SDRAM sampling edge under the existing forwarded-clock contract. They
are not additional SDRAM chip pins, and reset clearing them does not undo a write
or promise physical RAM retention.

## Phase sequence and backpressure

1. After `SD_ready`, the first sampled phase and each subsequent phase transition
   start exactly one access. The selected address, direction, `cpu_m1`, and write byte must
   be valid before that sampling edge. Phase 0 always reads video memory and
   phase 1 always reads or writes CPU memory; neither phase can be disabled.
2. The MMU captures address/direction/owner and `cpu_rw && cpu_m1` cache selection;
   the selected cache captures CPU write data on
   that same edge. CPU hits need no SDRAM request. CPU misses/writes and video
   reads send one request when SDRAM accepts it. Later input changes cannot
   modify the in-flight request.
3. Controller done plus `BRIDGE_rdata_valid` qualify refills and video data.
   CPU byte extraction follows the full-word cache response. Completion routes only to
   the captured owner, never to whichever bus happens to be selected later.
   Read-data outputs hold their values between their own valid pulses.
4. Keep the current phase until `phase_ready` is high, in addition to meeting
   the CPU's minimum half-cycle duration. A held phase never repeats its access.
5. Then change phase and present that phase's payload. `phase_ready` goes low
   until the new phase is sampled and serviced. It is not a replacement for the
   phase generator's normal half-cycle timing.

An early phase transition sets `phase_overrun`. The original request still
finishes and returns to its original owner, including completing a CPU write.
Afterward the MMU can sample the current differing phase, but intermediate phase
transitions are not buffered or replayed. Overrun is a protocol violation, not
normal arbitration. No MMU request FIFO or speculative abort is instantiated.

## Initialization, refresh, and integration

Release `reset_n` synchronously to `clk` after its clock/power are stable. The
controller initializes SDRAM while CPU/video access remains blocked; release the
CPU and valid video address generation after `SD_ready`. Reset cancels pending
operations and clears response/overrun flags; RAM retention is unspecified.

The former external MMU refresh ports are removed. A cache read hit pulses
`cpu_hit` alongside the cache response. The MMU forwards this opportunity as an
internal `BRIDGE_refresh_req`; if the controller is not ready, a pending bit
holds the request until acceptance. It drops afterward, allowing request rearming.
Misses, writes, and video accesses do not generate this opportunistic request.

CPU hit data still returns after two system-clock periods, without waiting for
refresh completion. `phase_ready` does not wait for refresh either; a following
SDRAM access can therefore stall behind refresh. Additional hits while one
request is pending can coalesce into that refresh. Normal phase scheduling is
tested to produce exactly one accepted refresh per hit, without repeated requests.

The SDRAM controller's automatic deadline refresh remains enabled as a backup
when hits are infrequent or absent. Either refresh source rebases the internal
timer. Refresh never produces CPU/video data completion; the controller closes
banks and observes recovery timing normally.

The current [LCD fetch scheduler](../lcd_controller/lcd_fetch_scheduler.v) uses a
fixed half-cycle deadline and has no wait-state handshake. It is not wired to this
MMU by this change. Connecting it requires stable generated video addresses and
verification that `video_rdata_valid` arrives before its sampling deadline, or
an explicit update to the phase/fetch timing to support backpressure.

The former `mem_addr/mem_rd/mem_wr` FIFO interface and `FIFO_DEPTH` parameter
have been removed. The cache keeps its pulse/32-bit interface inside the MMU,
which adapts each CPU phase into one request and selects the final byte afterward.
Only SDRAM done/read-valid owned by the captured instruction/data cache reaches
that instance; video completions cannot refill or replace either cache's entries.
Both caches must be ready before phase capture. Caches and controller reset together.

## Verification

```sh
bash verilog/sdram/tests/run_sdram_tests.sh --mmu-only
bash verilog/sdram/tests/run_sdram_tests.sh
```

Eleven controller configurations cover CAS 2/3 at 100.7/50.35 MHz, speed
grades 5/6/75, queue depths 1/2/3, minimum waits and shortened refresh.
The pin model checks BL=1 and returns one 32-bit beat. Independent command
counts require exactly one physical READ or WRITE per accepted request.
Directed writes cover all four byte lanes, column A8, row boundaries and
all banks; scoreboards check the other three bytes remain intact.
Each configuration completes 1219 operations and exercises all eleven FSM
states, including reset/overlap coverage. An RTL rejection test verifies
grade 75/CAS 2 cannot run at 100.7 MHz; the Tcl test checks all six speed/CAS
ratings and the input/output delay equations. The runner requires Verilator,
a C++ compiler, Tcl and Python 3.

The [phase testbench](tests/sdram_mmu_bridge_tb.sv) checks 50.35/100.7 MHz, CAS=2/3,
a shorter refresh interval, a two-entry cache, byte lanes, neighboring-byte
preservation, aligned video words, captured payloads, mandatory/held phases,
overrun routing, and reset. Directed MAIN/AUX writes verify packed video words
and shared CPU cache lines in MAIN/AUX0. Boundary checks cover
both 64 KiB halves of each shuffled range and both ends of every unshuffled
128 KiB window, with video addresses left unchanged.
All six configurations exercise independent instruction/data allocations and
conflicting words, write invalidation of both caches, and captured `cpu_m1` despite
live input changes. Each hit must trigger an accepted refresh. Tests force a hit
during backup-refresh recovery to verify pending-request retention. Alternating
conflicting CPU reads force sustained misses; a following quiet phase also
confirms timeout refresh without hits. Independent
cache/byte scoreboards check that hits take two clocks and issue no SDRAM read,
video does not fill CPU entries, and writes invalidate by index.

The public debug pins are checked against registered SDRAM commands and complete
recovery intervals. Each tested hit returns data with `DEBUG_refresh` high and
`DEBUG_active` low; misses/writes/video reads must show `DEBUG_active`. A watchdog
checks the refresh-start deadline every system clock after initialization, not
only when the next refresh arrives. Refresh gaps must remain within the
configured 7812 ns or shortened 3906 ns limit. The independent
SDRAM pin model also checks physical command timing and refresh spacing.
The suite uses temporary build directories and the local C++20 simulator flags.
Optional C++ host-model tests are skipped explicitly when their external sources
are absent. FPGA timing closure and physical CPU/LCD integration are not verified.

### Phase 6C-4 CPU latency correction

BRIDGE_read_captured signals the registered read word before closure.
BRIDGE_done/BRIDGE_rdata_valid retain their physical closure meaning.
CPU cache misses use capture; ST_CPU_DRAIN holds phase ownership
until closure. Video/writes retain the original path. No physical
SDRAM waits shortened. See the bridge design document for timing.
