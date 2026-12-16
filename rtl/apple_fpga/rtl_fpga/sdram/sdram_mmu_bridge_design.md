# Phase-Scheduled SDRAM MMU Design Reference

**Scope:** the current [sdram_mmu_bridge RTL](sdram_mmu_bridge.v), its instantiated
[SDRAM controller](sdram_block.v), and the [phase regression test](tests/sdram_mmu_bridge_tb.sv).
CPU accesses use two instances of [direct_mapped_cache](../cache/direct_mapped_cache.v)
and [pram](../p_memory/pram.v), after [CPU address shuffling](mmu_addr_shuffle.v).
Active-high `cpu_m1` selects instruction reads; low selects data reads. Writes
always use data and invalidate both caches. Video bypasses the shuffle and caches.
This describes the implementation, not a proposed Apple IIe address map.
The [interface quick reference](README.md) remains the short wiring guide.

**Verification baseline:** strict Verilog-2005 lint at 50/100 MHz; eight controller
and six MMU simulation configurations passed on 2026-10-16. Physical CPU/LCD
integration, FPGA resource use, and post-route timing are not verified.

The split-cache update (2026-10-19) passes strict lint, eight standalone cache
configurations, six MMU configurations, and both VGA memory/integration clock
profiles. Cache-hit responses retain their two-clock MMU latency.

## 1. Purpose and ownership

The MMU time-shares one SDRAM transaction path between two clients:

| CPU phase | Owner | Selected operation |
|---:|---|---|
| 0 | Video | Read the aligned 32-bit word containing `video_addr` |
| 1 | CPU | Shuffle `cpu_addr`, then perform a cached byte read or forwarded byte write according to `cpu_rw` |

The CPU's slow phase selects a client; it is not the clock of this RTL. Every
register updates on `posedge clk`, with active-low asynchronous reset assertion.
The MMU captures exactly one request per initialized phase, waits for its selected path's
completion, and returns the result only to that captured request's owner.
There are no access-enable inputs and no disabled phases.

```mermaid
flowchart LR
    CPU[CPU address] --> Shuffle[mmu_addr_shuffle]
    Shuffle --> Capture[Phase selection and request capture]
    Payload[CPU R/W, m1 and byte data] --> Capture
    Video[Video physical address] --> Capture
    Phase[Synchronous cpu_phase] --> Capture
    Capture --> Saved[Saved owner, address, direction, cache selection]
    Capture --> ICache[Instruction cache and pram]
    Capture --> DCache[Data cache and pram]
    Saved --> Control[IDLE / ISSUE / WAIT / CPU control]
    Control --> Mux[Owned request mux]
    ICache --> Mux
    DCache --> Mux
    Mux --> SDRAM[sdram_block]
    SDRAM --> ICache
    SDRAM --> DCache
    ICache --> Return[Saved-owner response routing]
    DCache --> Return
    SDRAM --> Return
    Saved --> Return
    Return --> Byte[CPU byte data, valid, done]
    Return --> Word[Video word data and valid]
    SDRAM --> Pins[Physical SDRAM pins]
    ICache --> Refresh[Cache-hit refresh request and pending bit]
    DCache --> Refresh
    Refresh --> SDRAM
    SDRAM --> Refresh
```

This module is a scheduler, CPU storage-address interleaver, and bus-width adapter.
It does not implement MAIN/AUX bank selection, ROM, soft switches, I/O, speculative
abort, multiple outstanding client operations, or clock-domain crossing. External
address-map/bank logic supplies the 24-bit CPU address before storage shuffling;
video supplies a physical 24-bit byte address directly.

For `cpu_addr[23:17] == 7'b0000000`, the physical CPU address is
`{cpu_addr[23:17], cpu_addr[15:0], ~cpu_addr[16]}`; otherwise it is unchanged.
This interleaves the first 64 KiB (MAIN) with the second 64 KiB (AUX), only within
the first 128 KiB. AUX1–AUX15 occupy linear banks at 0x020000..0x10FFFF;
remaining SDRAM backing addresses are linear. External MMU logic determines
Apple-visible RAM and other mappings.
The combinational shuffle precedes cache lookup and adds no pipeline stage.
Video bypasses this translation and reads the packed physical word directly.

## 2. Parameters

Five parameters configure SDRAM; `CACHE_INDEX_BITS` configures each CPU cache.
See the [W9825G6KH hardware configuration](README.md#w9825g6kh-hardware-configuration)
for the two-chip wiring, 32-bit single transfers, byte masks and CAS timing.

| Parameter | Default | Meaning |
|---|---:|---|
| `CLOCK_HZ` | 100700000 | Actual `clk` frequency used to derive SDRAM timing; does not generate the CPU phase |
| `POWERUP_DELAY_US` | 655 | SDRAM initialization power-up wait, in microseconds |
| `CAS_LATENCY` | 2 | SDRAM CAS latency; the controller supports 2 or 3 subject to its frequency checks |
| `T_REFI_NS` | 7812 | Maximum configured refresh interval, in nanoseconds |
| `CACHE_INDEX_BITS` | 8 | Index width of each cache; 256 entries and 1 KiB data each, 2 KiB total |
| `SPEED_GRADE` | 6 | W9825G6KH grade 5, 6 or 75; selects command timing and CAS clock limits |

Set `CLOCK_HZ = 50350000` for a 50.35 MHz system clock. Parameter legality is checked
by `sdram_block` and `direct_mapped_cache`. The cache uses 24-bit byte addresses
and `PARALLEL_READS = 0`; the MMU adds no refresh deadline counter.

## 3. External Signals

### Clock, phase, and status

| Signal | Direction | Width | Meaning |
|---|---|---:|---|
| `clk` | Input | 1 | Continuous system clock shared with the SDRAM controller |
| `reset_n` | Input | 1 | Active-low reset; assert asynchronously, release synchronously to `clk` |
| `cpu_phase` | Input | 1 | Synchronous client selector: 0 video, 1 CPU |
| `phase_ready` | Output | 1 | Current phase is initialized, sampled, and idle after its transaction |
| `phase_overrun` | Output | 1 | Sticky early-phase change, cache protocol overflow, or unknown-state report |
| `DEBUG_refresh` | Output | 1 | Controller REFRESH launch through recovery, including initialization; no read/write activity |
| `DEBUG_active` | Output | 1 | Controller ACTIVATE launch through completed read/write bank closure; excludes refresh and initialization |

`phase_ready` is permission to advance the current phase after its required
minimum duration. It is not a request acceptance pulse, an initialization-only
flag, or a guarantee that the next transaction will finish within a fixed time.
Changing `cpu_phase` immediately makes `phase_ready` low until the new phase has
been sampled and serviced. The phase source must sample readiness before changing
the phase, not require readiness to remain high afterward.

### CPU bus

| Signal | Direction | Width | Meaning |
|---|---|---:|---|
| `cpu_sdram_n` | Input | 1 | Active-low CPU select, captured with each phase; high skips cache/SDRAM reads, writes and invalidation, completes with `cpu_done` and no `cpu_rdata_valid`, and offers a refresh opportunity |
| `cpu_addr` | Input | 24 | Bank-selected CPU byte address, shuffled internally before capture and cache lookup |
| `cpu_rw` | Input | 1 | 1 is read; 0 is write |
| `cpu_m1` | Input | 1 | Active high: instruction read; low: data read; ignored for writes; sampled at phase capture |
| `cpu_wdata` | Input | 8 | Byte captured for a CPU write |
| `cpu_rdata` | Output | 8 | Selected byte from the completed 32-bit cache response |
| `cpu_rdata_valid` | Output | 1 | One-system-clock pulse accompanying updated CPU read data |
| `cpu_done` | Output | 1 | One-system-clock pulse for a completed CPU read or write |

An ordinary CPU read asserts `cpu_done` and `cpu_rdata_valid` together. A CPU
write asserts only `cpu_done`; `cpu_rdata` retains its previous value. Every high
phase performs one CPU access. These outputs do not implement a physical
6502/65C02 bidirectional bus driver or its electrical/output-enable timing.

### Video bus

| Signal | Direction | Width | Meaning |
|---|---|---:|---|
| `video_addr` | Input | 24 | Generated physical byte address, captured for the video read |
| `video_rdata` | Output | 32 | Entire aligned four-byte SDRAM read word |
| `video_rdata_valid` | Output | 1 | One-system-clock pulse accompanying updated video data |

Video is read-only here, with one fetch in every low phase. There is no separate
`video_done` because every video operation is a read, reported by
`video_rdata_valid`. A held low phase does not repeat the fetch.

### Physical SDRAM

| Signal | Direction | Width | Meaning |
|---|---|---:|---|
| `SD_data` | Bidirectional | 32 | Two parallel x16 SDRAM chips; one transfer per aligned read |
| `SD_addr` | Output | 13 | Multiplexed physical row/column/command address |
| `SD_ba` | Output | 2 | SDRAM bank selection |
| `SD_dqm` | Output | 4 | Active-high byte masks, one per physical byte lane |
| `SD_cs`, `SD_ras`, `SD_cas`, `SD_we` | Output | 1 each | Registered SDRAM command pins |
| `SD_clk` | Output | 1 | Same-phase forwarded system clock under the controller's board-timing contract |
| `SD_cke` | Output | 1 | SDRAM clock-enable output |
| `SD_ready` | Output | 1 | SDRAM initialization completed; not transaction-ready or phase-ready |

The MMU does not directly drive these pins or change controller timing. Its
former external refresh ports are removed; section 9 describes internal
cache-hit scheduling through the controller's existing refresh handshake.

### Debug signal implementation

The two debug outputs are synthesized by `sdram_block` and connected directly to
the identically named MMU outputs. They are state decodes, not new scheduling
state, and do not change request priority, SDRAM commands, or timing counters.

| Output | Asserting states | Start / end semantics |
|---|---|---|
| `DEBUG_refresh` | `ST_INIT_REFRESH`, `ST_REFRESH_WAIT` | Assert with registered REFRESH launch; drop when refresh recovery completes. Consecutive initialization refreshes can form one continuous high interval. |
| `DEBUG_active` | `ST_RCD`, `ST_READ_WAIT`, `ST_READ_CLOSE`, `ST_WRITE_WAIT`, `ST_PRECHARGE_WAIT` | Assert with registered ACTIVATE launch; remain high through data transfer, PRECHARGE, and recovery; drop with normal access completion. |

Both outputs are qualified by `reset_n`, so reset immediately drives them low.
The read/write and refresh state sets are disjoint: the outputs must never be
high together. Request queue occupancy does not assert either output by itself.
`BRIDGE_refresh_req_ready` must not substitute for `DEBUG_refresh`, because
readiness is permission to accept a refresh, not evidence that one is underway.

Flags use the controller's command-launch edge, not the following physical chip
sampling edge. Runtime timeout refresh deasserts `DEBUG_refresh` after recovery
even when `BRIDGE_refresh_done` is low because no explicit refresh request was
accepted. Thus the debug output observes both refresh sources uniformly.

There is no abort or rollback mechanism. Once ACTIVATE has launched,
`DEBUG_active` must remain high until the operation closes legally. The exception
is reset, which clears controller state and forces reinitialization; that is not
a guarantee that an already issued SDRAM write was canceled or retained.

## 4. Internal State and Request Capture

| Register or wire | Purpose / RTL review anchor |
|---|---|
| `state` | `ST_IDLE`, `ST_ISSUE`, `ST_WAIT`, or `ST_CPU` |
| `phase_seen` | A phase has been sampled since reset; makes the first initialized phase eligible without requiring a transition |
| `sampled_phase` | Last serviced/sampled phase value, preventing a held phase from reissuing |
| `phase_changed` | `!phase_seen || (cpu_phase != sampled_phase)` |
| `active_cpu` | Captured response owner; 1 CPU, 0 video |
| `active_write` | Captured direction; only a high CPU phase with `cpu_rw == 0` can write |
| `active_instruction` | Captured `cpu_phase && cpu_rw && cpu_m1`; selects instruction versus data cache until completion |
| `active_address` | Captured physical byte address, including CPU lane offset |
| `cpu_physical_addr` | Combinational shuffled CPU address used by the cache and CPU-phase capture |
| `capture_phase` | Initialized new phase in `ST_IDLE`, with cache ready |
| `cache_ready`, `cache_done`, `cache_overflow` | Both caches ready; selected cache completion; either cache protocol error |
| `cache_hit` | Cache's registered `cpu_hit` pulse, accompanying a genuine hit response |
| `cache_rdata` | Complete 32-bit cache response before CPU byte extraction |
| `cache_mem_addr`, `cache_mem_wdata`, `cache_mem_rd`, `cache_mem_wr` | CPU miss/write backend request |
| `cpu_memory` | `reset_n && (state == ST_CPU) && active_cpu`; qualifies CPU backend ownership |
| `bridge_address`, `bridge_wdata`, `bridge_read` | Request mux outputs connected to the controller |
| `dispatch` | Video request in `ST_ISSUE` or cache backend request in `ST_CPU`, qualified by readiness |
| `hit_refresh_event` | `cpu_memory && cache_done && cache_hit` |
| `hit_refresh_pending` | Retains an unaccepted hit-triggered refresh; reset clears it |
| `hit_refresh_req` | `reset_n && (hit_refresh_pending || hit_refresh_event)` |
| `hit_refresh_ready` | Controller's `BRIDGE_refresh_req_ready` |
| `hit_refresh_accept` | `hit_refresh_req && hit_refresh_ready` |
| `_unused_hit_refresh_done` | Controller's refresh completion; monitored by tests, not used to delay CPU response |
| `DEBUG_refresh`, `DEBUG_active` | Direct controller status outputs; independent of MMU client completion pulses |
| `controller_ready` | Instantiated controller's `BRIDGE_req_ready` |
| `controller_done` | Instantiated controller's `BRIDGE_done` |
| `controller_read_valid` | Instantiated controller's `BRIDGE_rdata_valid` |
| `controller_rdata` | Instantiated controller's complete 32-bit read word |

When `capture_phase` is true, the MMU samples the new
phase and unconditionally captures this tuple:

```verilog
active_cpu         <= cpu_phase;
active_write       <= cpu_phase && !cpu_rw;
active_instruction <= cpu_phase && cpu_rw && cpu_m1;
active_address     <= cpu_phase ? cpu_physical_addr : video_addr;
```

That same CPU-phase edge pulses `cpu_rd` on the selected instruction/data cache,
or `cpu_wr` on data plus `cpu_invalidate` on instruction for a write. The latter
clears validity without a memory operation or response. Each cache captures
`cpu_physical_addr` and the write byte as needed, then launches lookup
or indexed invalidation. Both captures therefore retain the same physical address,
including its translated byte-lane bits, even if live CPU inputs change later.
The MMU does not duplicate the cache's captured write-data register.

The captured tuple stays unchanged through issue and completion. The first
initialized phase requires an access even without an external phase transition.
After that access finishes, unchanged `sampled_phase` prevents the held phase
from repeating its request. Only a differing new phase starts the next access.

## 5. State Machine

```mermaid
stateDiagram-v2
    [*] --> ST_IDLE: reset
    ST_IDLE --> ST_IDLE: initialization or held phase
    ST_IDLE --> ST_ISSUE: initialized video phase
    ST_IDLE --> ST_CPU: initialized CPU phase, cache ready
    ST_ISSUE --> ST_ISSUE: controller not ready
    ST_ISSUE --> ST_WAIT: one request accepted
    ST_WAIT --> ST_WAIT: controller not done
    ST_WAIT --> ST_IDLE: route completed transaction to captured owner
    ST_CPU --> ST_CPU: cache lookup, miss, or write pending
    ST_CPU --> ST_IDLE: cache response and CPU byte completion
```

| State | Actions | Exit condition |
|---|---|---|
| `ST_IDLE` | Capture an initialized phase, launching cache request for CPU | Video enters `ST_ISSUE`; CPU enters `ST_CPU` |
| `ST_ISSUE` | Hold video address; gate request with readiness | Acceptance enters `ST_WAIT` |
| `ST_WAIT` | Wait for SDRAM done and qualify video data with read-valid | Return to `ST_IDLE` |
| `ST_CPU` | Route cache misses/writes to SDRAM and await cache response | `cache_done` produces CPU completion and returns to `ST_IDLE` |

Every non-reset clock defaults `cpu_done`, `cpu_rdata_valid`, and
`video_rdata_valid` low. Only completion routing raises them again, so pulses
last one system-clock period. Read-data registers are not cleared every cycle.

There is no MMU request FIFO and at most one owned transaction in flight, even
though the instantiated controller has its own request queue. A request accepted
in `ST_ISSUE` changes state to `ST_WAIT`, dropping `dispatch` and supplying the
low request interval required by the controller's one-request-per-assertion API.
CPU backend strobes likewise issue once on readiness, then wait for completion.
CPU hits issue no SDRAM read; the refresh opportunity is scheduled independently.

### Sequential ordering at a clock edge

The phase-capture `if` precedes the FSM `case` in the same sequential process;
both read the **pre-edge** `state`. Consequently:

- A phase captured in `ST_IDLE` does not issue its SDRAM request on that same edge.
- A completion in `ST_WAIT` or `ST_CPU` cannot capture the next phase on that edge.
- Changing phase on the completion edge while the old state is busy still
  sets overrun, even though the state becomes idle immediately afterward.
- An invalid FSM encoding enters the default recovery path: idle state,
  `phase_seen = 0`, and sticky overrun. This is not safe in-flight cancellation;
  normal recovery from a controller/MMU fault requires coordinated reset.

## 6. Data Path and Completion Qualification

The mux selects the direct video path or the CPU cache's backend request:

| MMU expression | Controller port |
|---|---|
| `bridge_address`: cache address for CPU, `active_address` for video | `BRIDGE_address` |
| `bridge_wdata`: cache byte for CPU, zero for video | `BRIDGE_wdata` |
| `bridge_read`: inverse cache write strobe for CPU, 1 for video | `BRIDGE_rw`, where 1 means read |
| `dispatch` | `BRIDGE_req` |
| `controller_ready` | `BRIDGE_req_ready` |
| `controller_rdata` | `BRIDGE_rdata` |
| `controller_read_valid` | `BRIDGE_rdata_valid` |
| `controller_done` | `BRIDGE_done` |

Video retires on `controller_done`, with data additionally requiring
`controller_read_valid`. Only the captured CPU cache receives done/read-valid as
`mem_done` and `mem_rdata_valid`. Refills require both together; writes require
done only. Video completions cannot refill CPU entries. The MMU uses `cache_done`
and the captured direction to qualify CPU read data. Independent early read-valid
would require separate capture and retirement logic.

CPU writes invalidate both caches by physical index regardless of tag or `cpu_m1`,
then forward the original byte through data exactly once without allocation.
This keeps instruction fetches coherent with CPU writes, including self-modifying
code. Conflicting instruction/data reads cannot evict each other. Video never
fills or replaces CPU entries. External writers require an explicit coherence
mechanism before being supported.

### CPU byte selection and video word order

The SDRAM read base is `active_address & 24'hfffffc`. The controller clears the
low read address bits internally. The MMU retains those bits for CPU extraction:

| `active_address[1:0]` | CPU output | Byte address |
|---:|---|---|
| 0 | `cache_rdata[7:0]` | base + 0 |
| 1 | `cache_rdata[15:8]` | base + 1 |
| 2 | `cache_rdata[23:16]` | base + 2 |
| 3 | `cache_rdata[31:24]` | base + 3 |

Video receives `controller_rdata` unchanged, regardless of the low bits of its
input address. In a shuffled range, each aligned word is
`{MAIN+1, AUX+1, MAIN+0, AUX+0}`; these four bytes provide 28 video bits when each
byte contributes seven bits. CPU lane selection uses the captured physical
address, not the pre-shuffle CPU address. CPU writes preserve the full translated byte address and update only
the addressed byte through controller-generated SDRAM masks. They do not perform
an MMU read-modify-write or alter video data outputs.

## 7. Clock-Edge Timing

Count **elapsed clock periods**, not the number of edge labels. Assume initialized
SDRAM, an idle MMU/controller/cache, no refresh stall, and a new phase.
The direct video sequence is:

| Edge | State before edge | What happens after edge |
|---|---|---|
| E0 | `ST_IDLE` | Sample phase/payload; enter `ST_ISSUE` |
| E1 | `ST_ISSUE` | Controller accepts the queued request; MMU enters `ST_WAIT` |
| E1 + L | `ST_WAIT` | Controller registers done/read-valid after L periods from its acceptance; MMU still sees the old completion value |
| E2 + L | `ST_WAIT` | MMU samples completion, updates client data/valid/done, and enters `ST_IDLE` |
| E3 + L | `ST_IDLE` | Another synchronous consumer can sample that response; an already changed phase may now be captured if it was presented after readiness |

The MMU response is valid during the period immediately following E2 + L.
`phase_ready` rises in that period only if the live phase still equals the
sampled phase. It can rise together with the selected client's response pulse;
it does not need to wait for that pulse to clear.

Video latency is **L + 2 periods**. CPU hits launch cache lookup at E0, register
the word at E1, and return the MMU byte at E2: **two periods**. The cache hit also
asserts an internal refresh request during E1 to E2, accepted at E2 if ready.
CPU misses issue SDRAM at E2 and return through cache/MMU registers at E4 + L:
**L + 4 periods**. Writes issue at E1 and return at E3 + L: **L + 3 periods**.
Using CAS=2, grade-6 core measurements with default timing guards gives:

| CLOCK_HZ | Core read | Core write | CPU hit | CPU miss | CPU write | Video read | CPU miss ns | CPU write ns | Video ns |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 100700000 | 13 | 12 | 2 | 17 | 15 | 15 | 168.818 | 148.957 | 148.957 |
| 50350000 | 11 | 9 | 2 | 15 | 12 | 13 | 297.915 | 238.332 | 258.193 |

Two-clock CPU hits are asserted in integration tests. Miss/write/video figures
are pipeline derivations from measured core latency, not worst-case bounds.
Request readiness stalls,
refresh, and phase-source alignment add latency. A consumer that samples outputs
on a rising edge observes them on the following edge, not earlier in the same
edge's nonblocking assignments.

The existing test uses nominal 48-system-clock half-phases at 100.7 MHz and
24-system-clock half-phases at 50.35 MHz, both about 476.663 ns. The tested traces needed no
phase stretching; that is not a proof that every possible refresh alignment,
parameter set, or physical CPU/video schedule meets a fixed 476.663 ns deadline.

## 8. Phase Advance and Overrun

The exact readiness expression is:

```verilog
phase_ready = reset_n && SD_ready && phase_seen && !phase_changed &&
              (state == ST_IDLE) && cache_ready;
```

The phase source must honor both its minimum half-cycle duration and this
readiness condition. Do not connect it to an unqualified free-running phase
generator and assume SDRAM latency always fits. A valid phase change presents
the next bus payload before the next MMU sampling edge.

If a different phase is observed while busy, `phase_overrun` latches high.
The old tuple is untouched, and its read/write still completes normally. If the
new phase is still different after completion, it can be sampled on a subsequent
idle edge. No transition queue exists: two early changes that return to the old
phase may lose the intermediate phase completely.

The overrun flag detects only phase differences visible on system-clock sampling
edges while `SD_ready` is high. It is not a glitch detector, an asynchronous
synchronizer, or a complete protocol monitor. For example, an external phase can
change after readiness fell because initialization is incomplete without this
flag reporting a transaction overrun.

## 9. Reset, Initialization, and Refresh

Reset clears MMU state, captured payload, phase history, read data, response
pulses, overrun, pending refresh, and cache validity; `pram` data/tags are not reset.
The cache and controller share `reset_n`, canceling their
queue/in-flight work and restarting SDRAM initialization. Data retention is not
guaranteed. Synchronous reset release and a valid stable system clock remain
integration requirements.

Before `SD_ready`, phase transitions and bus payloads are not captured, and
`phase_ready` stays low. After initialization, `phase_seen == 0` makes the current
phase eligible even if no external phase edge has occurred. There is no separate
CPU-release output; the top level must hold the CPU/video clients until memory
and their address generation are ready.

The MMU has no external refresh sideband. A registered cache `cpu_hit` accompanies
its hit response; `hit_refresh_event` qualifies it with CPU ownership/completion.
Misses, writes, and video reads cannot trigger an opportunistic refresh.

The request is `hit_refresh_pending || hit_refresh_event`, gated by reset.
Acceptance clears pending; otherwise a hit sets it. Thus a hit arriving while
backup refresh is recovering remains asserted until the controller can accept it.
The request then drops for rearming. A hit coincident with an existing pending
request's acceptance is covered by that refresh; repeated opportunities while
pending can coalesce rather than creating an unbounded refresh queue.

The controller's existing handshake accepts once per assertion. If idle, it may
launch refresh at the same edge the MMU registers the CPU hit response. If busy,
it completes the current operation before refreshing legally. CPU data and
`phase_ready` do not wait for refresh completion; the following SDRAM access may
wait behind it. Refresh does not generate normal controller done/read-valid.

The automatic `T_REFI_NS` deadline stays enabled as backup when hits are absent.
Every actual refresh rebases that timer, including one shared with an opportunistic
request on the deadline boundary. Readiness describes the finished current phase,
not whether the SDRAM controller is presently available for the next access.

## 10. RTL Review Checklist

| Review point | Expected implementation / unresolved boundary |
|---|---|
| Phase clock domain | `cpu_phase` and the selected payload meet `clk` setup/hold; synchronizing phase alone is insufficient for an asynchronous multi-bit bus |
| CPU payload timing | Address, direction, and especially write data are ready at phase capture; this has not been proven for a physical Apple IIe CPU |
| One request per phase | Every initialized phase captures a transaction; held `sampled_phase` prevents reissue |
| Request acceptance | Video dispatches in `ST_ISSUE`; CPU misses/writes dispatch only under `ST_CPU` ownership; hits issue no read |
| Saved payload | `active_*` fields stay unchanged until completion; writes preserve both byte-offset bits |
| Response ownership | Route using `active_cpu`, never live `cpu_phase`; CPU/video responses cannot coincide |
| Read validity | Refills/video data require done plus read-valid; video cannot refill CPU entries; writes cannot assert CPU read-valid |
| Data stability | CPU/video read data retain their old values except on their own qualified read update |
| Phase backpressure | Phase generation honors `phase_ready`; busy-edge changes are errors, not normal pipelining |
| Error recovery | Overrun is sticky and does not cancel a write; invalid-state fallback is not transaction-aware recovery |
| Refresh | Genuine CPU hits request refresh once; pending survives backpressure; misses/writes do not trigger it; backup deadline stays controller-owned |
| Debug refresh | Launch/recovery window for either refresh source; not request-ready; initialization is visible but excluded from runtime deadline assertions |
| Debug access | Full non-cancelable read/write window, including closure; low throughout a CPU cache-hit phase |
| System map | CPU addresses are shuffled before cache lookup and lane capture; video addresses are already physical; future ROM/MMIO redirection requires address routing |
| Cache boundary | Cache words precede CPU byte extraction; video bypasses the cache; speculation stays disabled |
| Board timing | System/forwarded clocks, SDRAM I/O timing, CDC, pin placement, and CPU bus timing require hardware signoff |

The current [LCD fetch scheduler](../lcd_controller/lcd_fetch_scheduler.v) has a
fixed half-cycle deadline and no memory-ready handshake. Its top-level connection
must either meet that deadline for all supported cases or explicitly incorporate
phase/fetch backpressure. It is not automatically compatible merely because its
phase polarity matches this MMU.

## 11. Verification Map and Commands

The phase testbench uses independent byte-memory and cache scoreboards plus the existing
[pin-level SDRAM model](tests/sdram_device_model.sv). It observes request capture,
dispatch, and response independently, checks the saved tuple against the presented
bus, and compares returned data against the reference memory.

| Behavior | Current directed/scoreboard coverage |
|---|---|
| CPU/video selection | Alternating phases across all four SDRAM banks; only selected address is used |
| CPU address shuffle | Independent physical-address reference; MAIN/AUX0 packing and shared cache lines; shuffled/unshuffled window boundaries |
| CPU byte writes/reads | All four offsets, neighboring-byte preservation, read-valid versus write completion |
| Video reads | Full aligned words at all low address offsets; physical addresses bypass the CPU shuffle |
| CPU cache | Zero-read hits after two clocks, indexed invalidation, conflict replacement, and uncached video bypass |
| Split caches | Conflicting instruction/data words coexist; same address allocates separately; writes invalidate both for every byte lane and differing tags |
| Payload capture | Live address/data/direction/`cpu_m1` changed after capture; request and selected cache remain unchanged |
| Initial and mandatory phases | First initialized low phase performs a video read; every later phase performs its selected transaction |
| Held phase | No duplicate access or repeated response |
| Response pulses | One pulse, correct owner, data hold without read-valid |
| Initialization | No accepted/issued access or phase-ready before SDRAM initialization |
| Refresh | One accepted refresh per tested hit, no-hit timeout fallback, hit during backup recovery, held-request acceptance once, and no false client response |
| Debug activity | SDRAM command/recovery monitor requires `DEBUG_active` for misses, writes, and video reads; forbids it for cache hits |
| Debug refresh | Every tested hit returns valid data while `DEBUG_refresh` is high and `DEBUG_active` is low |
| Refresh deadline | Sustained conflict misses and a quiet phase exercise timeout refresh; a continuous runtime watchdog fails on a late or missing refresh |
| Early phase | Sticky overrun; original CPU response followed by the currently held video phase |
| Reset | Interrupt a read, reinitialize, and service new CPU/video operations without stale response |

Six MMU cases cover 50.35/100.7 MHz with CAS=2/3, shorter refresh at 50 MHz, and a
two-entry caches. Each reports 1776 operations, 74–75 CPU hits, and the same
number of hit-triggered refreshes, with additional backup refreshes during
quiet/miss intervals. The full suite
also runs eleven controller cases for queue depths, timing guards, refresh, and
controller-state coverage. Optional C++ host-model checks explicitly skip when
their external sources are absent from this checkout.

### Public-pin monitor and deadline checks

The test no longer uses private SDRAM FSM states to wait for refresh or access
start. It waits on `DEBUG_refresh` or `DEBUG_active`. An independent monitor
reconstructs activity from the registered command pins and configured recovery
delays, then compares that expectation against both debug outputs every clock.
For normal accesses, the monitored window includes the final controller edge
that retires the precharge wait, not just the minimum tRP interval.

The cache scoreboard predicts whether a phase requires memory. Cache-hit phases
must never see `DEBUG_active`, must still return the expected byte in two clocks,
and must see `DEBUG_refresh` at their response edge. Miss/write/video phases must
see an active window before completion. Start counts include any access later
interrupted by reset and therefore need not equal completed transaction counts.

After a write invalidates an index, 16 alternating conflicting CPU reads force
misses, with uncached video reads interleaved. No new hit-refresh event is allowed
in that interval. Timeout refresh must still occur, and another quiet interval
must also produce refresh without a hit. A forced hit during backup recovery
continues to check held-request acceptance exactly once.

At every initialized system-clock edge, elapsed clocks since the last registered
REFRESH command must not exceed `floor(T_REFI_NS * CLOCK_HZ / 1000000000)`.
Initialization commands seed that timestamp, but the deadline assertion arms only
after `SD_ready`. The check fails if refresh disappears entirely; it does not
wait for a future edge to measure the violation. Runtime debug starts are
cross-checked against REFRESH launch, while the SDRAM pin model independently
checks the chip-side command spacing and bank timing.

W9825G6KH grade-6 measurements from the updated regression (2026-10-19):

| MMU configuration | Required maximum gap, ns | Largest debug-observed gap, ns |
|---|---:|---:|
| 100.7 MHz, CAS=2 | 7812 | 7766 |
| 50.35 MHz, CAS=2 | 7812 | 7746 |
| 100.7 MHz, CAS=3 | 7812 | 7756 |
| 50.35 MHz, CAS=3 | 7812 | 7746 |
| 50 MHz, CAS=2, shorter refresh | 3906 | 3740 |
| 50 MHz, CAS=2, two-entry cache | 7812 | 7740 |

These are regression observations, not a proof for all request schedules or a
substitute for the configured SDRAM part's temperature/timing requirements and
board-level signoff. The eleven core cases also check that debug flags
match access/refresh commands, do not overlap, and clear on completion/reset.

```sh
bash verilog/sdram/tests/run_sdram_tests.sh --mmu-only
bash verilog/sdram/tests/run_sdram_tests.sh
```

For an isolated strict RTL check from the workspace root:

```sh
verilator --lint-only --language 1364-2005 --Wall \
    --top-module sdram_mmu_bridge -GCLOCK_HZ=100700000 \
    verilog/p_memory/pram.v verilog/cache/direct_mapped_cache.v \
    verilog/sdram/mmu_addr_shuffle.v verilog/sdram/sdram_block.v \
    verilog/sdram/sdram_mmu_bridge.v
```

Repeat at `-GCLOCK_HZ=50350000` for 50.35 MHz. Passed simulations do not establish
maximum memory-stall latency, all phase-violation cases, metastability safety,
physical 6502/65C02 write-data timing, external-writer cache coherence, or FPGA timing closure.

## Phase 6C-4 correction: early CPU response with physical closure retained

The 50.35 MHz/CAS2/1953 ns integrated trace at CPU $73E2 (rise
2468103) shows REFRESH +4, ACT +11, READ sampled +14, PRECHARGE
sampled +19, controller idle +21, bridge phase_ready +23, no CPU
response before the falling edge +24. The additional Apple system
response register is outside the original standalone bridge budget.

The controller exports BRIDGE_read_captured: one pulse with the
existing registered DQ capture. BRIDGE_done/rdata_valid still indicate
physical closure; all command, capture, DQM, recovery and refresh
waits remain unchanged. The selected CPU cache refills on capture;
writes and video remain closure-based. The bridge responds at
capture+2 then enters ST_CPU_DRAIN until original controller done.
No duplicate completion or next phase capture during drain. Existing
overrun checks remain. Cache hits are unchanged.

The old miss latency figures and ST_CPU-to-IDLE description above
refer to the closure-based response. CPU read response is earlier by
N_RP+2 clocks (4 at 50.35 MHz, 5 at 100.7 MHz for grade 6/default
guards). The failing trace predicts Apple system completion +20
instead of +24, CAS3 +21. Analytical, not measured. Physical
phase-ready still waits for closure. Core and MMU benches independently
score capture, response and physical close. Re-run those benches and
all integration/standalone regressions before acceptance.

### Verification acceptance at 7ac4c82

Owner supplied passing standalone results: 11 core configurations,
6 MMU configurations, 2,743 early reads at capture+2, no stretched
phases, all refresh limits respected. Original failing integrated
profile and full default/extended matrix subsequently reported green.
The predicted +20/+21 response offsets above remain analytical, not
measured worst-case margins. See INTEGRATION_VERIFICATION.md for the
acceptance record. Board timing/STA remains a separate gate.
