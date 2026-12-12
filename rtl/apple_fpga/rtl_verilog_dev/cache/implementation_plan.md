# Verilog Cache Implementation Plan

**Status:** standalone cache RTL and unit tests implemented. Strict Verilog-2005
lint and eight mock-memory configurations pass. Sequential CPU-phase integration
and hit-triggered refresh pass six real-SDRAM-model cases. The MMU instantiates
separate instruction/data caches selected by active-high `cpu_m1`; writes use
the data cache and invalidate both. Video is uncached.
Parallel cancellation remains mock-tested only; real SDRAM abort, synthesis,
and timing are pending. The SDRAM command/timing core is unchanged.
**Design contract:** [Direct-mapped cache architecture](architecture.md).

## 1. Implementation boundary and artifacts

The synthesizable [direct_mapped_cache](direct_mapped_cache.v) is Verilog-2005 and
instantiates the existing [pram](../p_memory/pram.v) for packed tag/data storage.
The validity vector and blocking FSM remain in the cache module; no separate
replacement engine, cache write buffer, or new SDRAM controller is needed.
Testbenches may use SystemVerilog, as the existing SDRAM tests do.

Current cache layout:

```text
verilog/cache/
    architecture.md
    implementation_plan.md
    direct_mapped_cache.v
    tests/
        direct_mapped_cache_tb.sv
        run_cache_tests.sh
```

Do not change the existing SDRAM RTL during the standalone sequential-cache work.
The optional parallel variant first requires the narrowly scoped queued-read
abort extension in section 8; it is not supported by the current controller.
Integration wiring belongs at the MMU's cacheable physical-RAM boundary; the
current [MMU](../sdram/sdram_mmu_bridge.v) now instantiates two caches before CPU
byte extraction. Its existing testbench owns real-SDRAM integration coverage;
no duplicate cache-specific SDRAM testbench is needed.

## 2. Parameters and proposed interface

| Parameter | Default | Contract |
|---|---:|---|
| `ADDR_WIDTH` | 24 | Width of a physical byte address |
| `INDEX_BITS` | 8 | Width of `ADDR_L`; entry count is `2 ** INDEX_BITS` |
| `PARALLEL_READS` | 0 | 0: lookup before memory read; 1: speculative read with abort sideband |

Derive `TAG_BITS = ADDR_WIDTH - INDEX_BITS - 2` and `LINE_COUNT` locally.
Keep cached/read data fixed at 32 bits and write payload fixed at 8 bits to match
the SDRAM controller. Enforce `ADDR_WIDTH >= 4`, `INDEX_BITS >= 1`,
`INDEX_BITS <= ADDR_WIDTH - 3`, and a positive integer-representable `LINE_COUNT`.
For a 32-bit signed integer depth expression, restrict `INDEX_BITS <= 30`.
The SDRAM integration uses `ADDR_WIDTH = 24`; other widths are only
valid with a compatible downstream interface.

CPU-facing ports:

| Port | Direction | Width | Meaning |
|---|---|---:|---|
| `clk` | Input | 1 | Shared system clock |
| `reset_n` | Input | 1 | Active-low reset; synchronized release |
| `cpu_addr` | Input | `ADDR_WIDTH` | Physical byte address |
| `cpu_invalidate` | Input | 1 | Exclusive ready-qualified pulse clearing the indexed valid bit; no memory request or completion |
| `cpu_rd`, `cpu_wr` | Input | 1 each | Mutually exclusive request pulses |
| `cpu_wdata` | Input | 8 | Byte to write |
| `cpu_rdata` | Output | 32 | Registered containing word; meaningful on read completion |
| `cpu_req_ready` | Output | 1 | Able to accept one request at this edge |
| `cpu_done` | Output | 1 | One-clock response for an accepted read or completed write |
| `cpu_overflow` | Output | 1 | Sticky busy-request or simultaneous-read/write violation |
| `cpu_hit` | Output | 1 | One-clock read-hit pulse alongside `cpu_done`; MMU refresh trigger |

Memory-facing pulse ports for the
[SDRAM controller](../sdram/sdram_block.v) transaction boundary:

| Port | Direction | Width | Meaning |
|---|---|---:|---|
| `mem_addr` | Output | `ADDR_WIDTH` | Aligned read base or original write byte address |
| `mem_rd`, `mem_wr` | Output | 1 each | Exactly one accepted request pulse |
| `mem_wdata` | Output | 8 | Captured write byte |
| `mem_rdata` | Input | 32 | Returned read word |
| `mem_req_ready` | Input | 1 | Backend can accept a request |
| `mem_done` | Input | 1 | Backend completes the outstanding read/write |
| `mem_rdata_valid` | Input | 1 | Qualifies returned read data with completion; required for refill |
| `mem_abort` | Output | 1 | Cancel an accepted speculative read on a confirmed hit |
| `mem_abort_ack` | Input | 1 | Cancellation retirement; tie low in sequential mode |
| `mem_abort_late` | Input | 1 | Cancellation rejected; drain normal completion; tie low in sequential mode |

No CPU response-ready, refresh ports, or byte strobes are required on the cache.
The controller derives byte strobes from the write address. The [phase MMU](../sdram/README.md)
adapts its external phase bus to these internal pulse ports and bypasses cache
for video. It schedules refresh from `cpu_hit`, holding the request until accepted;
the controller's automatic timeout remains enabled as backup.
Section 8 describes the controller extension needed for real parallel abort.
Retain read data between responses; its value on write completion is irrelevant.

## 3. Implement storage and capture first

Use a `pram` instance for packed tag/data plus a separate validity vector:

```verilog
reg [LINE_COUNT-1:0] valid_bits;
wire [32+TAG_BITS-1:0] lookup_entry;
reg lookup_valid;
```

Pack each RAM word as `{data[31:0], tag[TAG_BITS-1:0]}`. Thus the cached data
occupies `[TAG_BITS+31:TAG_BITS]` and the tag occupies `[TAG_BITS-1:0]`.
Configure `pram` with `DATA_WIDTH = 32 + TAG_BITS`, `DEPTH = LINE_COUNT`, and
`ADDR_WIDTH = INDEX_BITS`. Drive `rden` on an accepted CPU read and use incoming
`cpu_addr[INDEX_BITS+1:2]` as `rdaddress`. Its registered `q` updates after that
edge; the cache consumes it on the following edge. Drive refill `wren` only on
a read completion that belongs to a miss, using the captured index/tag and
`mem_rdata`. The blocking FSM avoids lookup/refill collisions and does not rely
on a device-specific read-during-write mode.

Latch the full address, derived index/tag, write byte, and operation at request
acceptance. Capture `lookup_valid` with the synchronous RAM read. Never use live
CPU address/data after acceptance, including during downstream stalls or refill.

Reset the validity vector and control/response state in the control process,
but do not reset `pram` storage or require `lookup_entry` to have initialized data.
Use a single sequential owner for each register/array. Add configuration checks
consistent with the SDRAM module's synthesis-excluded simulation checks, and
reject illegal configurations before relying on zero-width part-selects.

**Completed check:** strict lint passes, and unit tests refill then reset without
clearing `pram`, proving that retained tag/data do not hit until validity is restored.

## 4. Implement the sequential blocking FSM

| State | Action | Next state |
|---|---|---|
| `IDLE` | Assert CPU readiness. Capture one legal request. For a read, launch RAM lookup; for a write, clear indexed validity immediately | Read: `LOOKUP`; write: `ISSUE` |
| `LOOKUP` | Compare captured validity/tag. Hit: pulse registered response. Miss: clear indexed validity | Sequential hit: `RESPOND`; sequential miss: `ISSUE`; speculative miss: `WAIT_MEM` or immediate completion; speculative hit: response/cancellation retirement |
| `ISSUE` | Hold captured memory address/payload. Pulse read/write only when downstream ready | Accepted memory request: `WAIT_MEM`; otherwise stay |
| `WAIT_MEM` | Wait for completion. Read: write returned data/tag, set valid, register response. Write: leave entry invalid | Completion: `RESPOND`; otherwise stay |
| `RESPOND` | Assert `cpu_done` for one cycle with registered data; keep CPU readiness low | `IDLE` |
| `WAIT_ABORT` | CPU hit response already sent; wait for cancellation retirement | Acknowledgement/normal completion: `IDLE`; rejection: `WAIT_DRAIN` |
| `WAIT_DRAIN` | Discard a late speculative read; do not refill or send another CPU response | Normal completion: `IDLE` |

Implement read/write acceptance as `cpu_req_ready && !cpu_invalidate && (cpu_rd ^ cpu_wr)`.
An exclusive `cpu_invalidate` while ready clears validity at `cpu_addr` and stays
idle without a response. Simultaneous strobes or any request while busy set
`cpu_overflow` and perform no new transaction or invalidation. A continuously asserted read/write strobe is a protocol
violation, not a request that can be held through a stall.

Derive readiness from reset and `IDLE`. Pulse the registered `cpu_done` when a
lookup hits or an accepted memory operation completes, then clear it on the next
clock even if speculative retirement is still pending. `RESPOND` ends the usual
response cycle without accepting another request.
For a hit, E0 accepts/reads RAM, E1 compares/registers data and enters `RESPOND`,
and E2 ends the response cycle. The next request is accepted only at a later
edge with readiness high. There is no combinational CPU-address-to-data hit path.
Thus a hit takes one clock period from acceptance to registered response, using
two rising edges. No extra address-register stage is inserted before `pram`.

Generate downstream strobes only in `ISSUE` with `mem_req_ready` high, and leave
that state at the acceptance edge. Never repeat a request in `WAIT_MEM`.
Reads clear address bits `[1:0]`; writes preserve all bits. On read completion,
require both `mem_done` and `mem_rdata_valid`, update RAM/validity on the same
edge, and return `mem_rdata` directly through
the response register, avoiding an extra RAM lookup.

The SDRAM controller completes requests later than their acceptance edge; the FSM
relies on that contract. An adapter permitting same-edge completion would require
explicit completion handling in `ISSUE`. Ignore completion inputs when no memory
operation is outstanding. There is no timeout-generated success response.

**Next checks:** prove cold miss followed by hit, then conflicting replacement,
then write invalidation and reload. These checks now pass in the unit test matrix.
Parallel mode also handles a read completion present during `LOOKUP`: refill on
a miss, discard on a hit, and never issue a duplicate read.

## 5. Standalone verification

Build the unit testbench around a byte-addressed reference memory and a delayed
mock bridge with configurable readiness/completion stalls. Record accepted CPU
requests and downstream requests separately; compare returned words against the
reference memory, not against the DUT's internal data array.

| Test | Required result |
|---|---|
| Reset with stale/nonzero RAM contents | Every entry misses until refilled; no phantom completion |
| Cold read, then repeat | Exactly one backing read; second access hits with identical data |
| All four read byte offsets | Same index/tag and same complete aligned word |
| Different indices | Entries coexist; later reads hit independently |
| Same index, different tags | Replacement occurs; alternating conflicting words keeps missing |
| Invalid entry with matching stale tag | Miss, never return stale data |
| Write to resident word, each byte lane | Immediate whole-entry invalidation; one byte write; later read refills updated word and preserves other bytes |
| Write with different tag but same index | Resident entry still invalidates, with no tag-gated exception |
| Write to invalid entry | One backing write, no allocation; next read misses |
| Invalidate-only pulse | Clear indexed validity even for a different tag; no memory traffic or response; other indices survive |
| Write followed by read | Read cannot be accepted before the write response and observes completed write |
| Downstream not ready / delayed completion | Captured address/data stay stable; exactly one memory request and one CPU response |
| Live CPU inputs change after acceptance | Lookup, write, refill index, and stored tag still use captured request |
| Request while busy / simultaneous strobes | Sticky error; rejected operation has no cache/memory effect |
| Coordinated reset during lookup/issue/wait/response | Validity cleared and pending work canceled; no late refill or response |

Assert that memory read/write pulses are exclusive, no second memory transaction
is issued before completion, sequential hits issue no memory requests, writes
never set valid, and every non-canceled accepted CPU operation produces exactly
one response. Parallel hits may have an accepted speculative read to cancel;
their additional assertions are specified in section 8.
Verify that `cpu_done` is one cycle and that write completion follows backing
completion. Drive mock completions only for accepted requests and cancel them
when performing the coordinated-reset tests.

Test the default parameters, `INDEX_BITS = 1`, and at least two other practical
index widths. Exercise a one-bit tag using a small standalone address width
(for example `ADDR_WIDTH = 6`, `INDEX_BITS = 3`), rather than a huge RAM array.
Add negative configuration tests for zero index width and a missing tag.

## 6. Sequential SDRAM integration verification

The cache, [phase MMU](../sdram/sdram_mmu_bridge.v), and
[SDRAM device model](../sdram/tests/sdram_device_model.sv) are exercised by the
existing [MMU testbench](../sdram/tests/sdram_mmu_bridge_tb.sv). Reuse conventions from
[the existing SDRAM testbench](../sdram/tests/sdram_block_tb.sv); do not create
another behavioral SDRAM implementation.

The MMU launches one request per CPU phase. `cpu_m1=1` selects the instruction
cache for reads, `0` selects data; writes always use data and simultaneously pulse
instruction `cpu_invalidate`. Selection is captured alongside address/direction,
so later input changes cannot reroute a response. Controller readiness/done/read-valid
are gated to the captured cache alone. The MMU extracts the byte after the 32-bit
cache response. Video never refills CPU entries. Cache overflow feeds sticky `phase_overrun`, and
phase readiness includes cache readiness. Its former external refresh ports
are removed; hit-triggered refresh is internal and does not delay CPU completion.

The six cases cover 100/50 MHz with CAS=2/3, shorter refresh at 50 MHz, and
two-entry caches. Independent instruction/data shadow caches predict hits and
SDRAM request counts. Coverage includes instruction/data conflicts without cross
eviction, independent allocation of the same address, writes with either `cpu_m1`
value, invalidation of both caches on every byte lane and differing tags, video
bypass, byte preservation, no-hit backup refresh,
pending retention during refresh recovery, owner routing, and coordinated reset.
The MMU exposes controller `DEBUG_refresh` and `DEBUG_active`. Tests check that
hits return valid data during refresh without an active-access window, while
miss/write/video phases produce an active window. Sustained conflict misses and
a quiet interval verify backup refresh, with a per-clock watchdog enforcing the
configured refresh deadline and a separate SDRAM pin model checking chip timing.

Run at the controller's 100 MHz and 50 MHz configurations. Cover initialization,
a real read miss/hit, all byte write lanes with neighboring-byte preservation,
conflicting replacement, and accesses delayed by automatic/external refresh.
Check that refresh produces no CPU response and leaves cached data valid.
Observe the existing CPU-release-after-`SD_ready` reset convention.

System integration must ensure physical address translation before the cache,
MMIO routing outside it, phase-source backpressure, and all writes to cached RAM
passing through it. Physical CPU/LCD top-level wiring remains unverified.

## 7. Build, synthesis, and completion gates

From the workspace root, the future RTL should pass strict Verilog-2005 lint:

```sh
verilator --lint-only --language 1364-2005 --Wall \
    --top-module direct_mapped_cache \
    verilog/p_memory/pram.v verilog/cache/direct_mapped_cache.v
```

The [unit testbench](tests/direct_mapped_cache_tb.sv) and
[test runner](tests/run_cache_tests.sh) pass both modes for these configurations:

| ADDR_WIDTH | INDEX_BITS | CLOCK_HZ |
|---:|---:|---:|
| 24 | 8 | 100000000 |
| 24 | 1 | 50000000 |
| 6 | 3 | 100000000 |
| 24 | 10 | 50000000 |

Each case runs strict RTL lint plus directed and randomized byte-memory
scoreboarding. Tests cover second-edge hit responses, all byte offsets/lanes,
same-index tag conflicts, no write allocation, downstream stalls, captured
payloads, rejected CPU requests, coordinated reset, immediate speculative-read
completion, delayed cancellation acknowledgement, and poisoned late-read data
that must not replace a valid hit. Controller command behavior is represented by
the mock interface, not verified against real SDRAM in these tests.

The runner resolves the workspace root relative to its own location and uses current
`verilog/...` paths, not older `rtl/...` paths. Use temporary Verilator `--Mdir`
directories with cleanup so generated artifacts do not modify existing outputs.
For timed SystemVerilog simulations, use `--binary --timing --sv --assert` and
`-CFLAGS "-std=c++20"` for the local Verilator/toolchain combination.

The single test entry point is:

```sh
bash verilog/cache/tests/run_cache_tests.sh
```

After simulation passes, synthesize for the target FPGA. Check inferred block
RAM for tag/data, register-based validity, actual memory packing, and timing of
the synchronous RAM/tag comparison/response path at the selected clock. Confirm
that reset does not expand the tag/data RAM into individually resettable flops.
Resource use and timing closure are hardware-tool gates, not simulation results.

Implementation is complete when strict lint, directed/scoreboard unit tests,
SDRAM integration tests, and the target synthesis/timing checks pass. Document
the chosen index width and any outstanding system-integration or hardware gates.
Unit lint/tests and sequential real-SDRAM integration have passed. Negative
parameter tests, physical CPU/LCD integration, synthesis, resource packing,
and timing closure remain pending.

## 8. Optional queued-abort and parallel implementation

### Phase A: controller cancellation before ACTIVATE

Implement the architecture's `BRIDGE_abort`, `BRIDGE_abort_ack`, and
`BRIDGE_abort_late` contract in `sdram_block` before enabling speculation. Do not
start by adding active-row abort states or by resetting the controller on a hit.

1. Define an eligible cancellation as the sole outstanding accepted read still
    queued, with its ACTIVATE not yet registered. Qualify it from captured queue
    state, not the current `BRIDGE_rw` or address input.
2. Arbitrate cancellation before dequeue. At a simultaneous abort/dispatch edge,
    remove the read without registering `CMD_ACTIVE`. Include cancellation in
    the FIFO pop/count logic and readiness accounting; preserve unrelated state.
3. Generate one acknowledgement and suppress normal completion/read-valid for
    that canceled transaction. Leave refresh/initialization progressing normally.
4. Reject late/invalid attempts and writes with the late indication. An already
    active access follows its existing timing and ordinary completion path.
5. Preserve request rearming: a canceled request still requires `BRIDGE_req` to
    go low before a new assertion. Clear abort status on coordinated reset.
6. Tie abort low in every legacy controller instantiation, including the MMU
    bridge and existing testbenches; terminate unused status outputs intentionally.
    Keep legacy FIFO and write behavior unchanged when abort is unused.

Reuse the existing controller testbench/device model for directed cancellation
cases. An acknowledgement is not proof of savings: monitor SDRAM commands and
assert that a canceled queued read produces **zero ACTIVATE/READ commands**.

| Controller test | Required result |
|---|---|
| Abort at first possible dequeue edge | Abort wins; one acknowledgement; no normal completion or ACTIVATE |
| Abort queued read during initialization/refresh | Queue entry retires; maintenance proceeds and its status is unchanged |
| Abort after ACTIVATE was registered | One late indication; original read closes and completes legally |
| Abort during CAS/burst/close | Late indication; no timing shortcut or DQ conflict; original completion remains |
| Abort a write | Rejected; write data and completion preserved |
| Deassert/reassert request after cancellation | Next request is accepted once and returns its own data |
| Reset during a cancellation attempt | No stale acknowledgement/completion after reset |

Retest the existing 50/100 MHz, CAS latency 2/3, and FIFO-depth cases with abort
tied low. Run cancellation cases at both frequencies using the same strict
Verilog-2005 lint and temporary timed-simulation build conventions. The SDRAM
device model must continue to enforce tRAS, tRP, tRC, refresh, and write recovery.

### Phase B: direct-controller cache integration

Use the sequential implementation as the default/reference. Add a selectable
parallel-read integration with the real controller only after Phase A passes.
The cache-side `PARALLEL_READS` variant already passes mock-memory tests.
CPU-facing ports and logical
read-allocate/write-invalidate policies stay unchanged; there is still only one
outstanding CPU operation and one owned memory transaction.

At the direct-controller boundary, map requests and responses as follows:

| Cache-side meaning | Controller-side signal |
|---|---|
| Address and write byte | `BRIDGE_address`, `BRIDGE_wdata` |
| Read or write pulse | `BRIDGE_req = mem_rd || mem_wr`, `BRIDGE_rw = mem_rd` |
| Request readiness | `BRIDGE_req_ready` |
| Read word and normal completion | `BRIDGE_rdata`, `BRIDGE_done` |
| New `mem_abort` output | `BRIDGE_abort` |
| New `mem_abort_ack`, `mem_abort_late` inputs | `BRIDGE_abort_ack`, `BRIDGE_abort_late` |

The MMU integrates sequential cache operation before CPU byte extraction, with
video bypass. Future abort-capable integration must preserve ownership and wait
for cancellation retirement before phase readiness. Refresh remains MMU/controller
owned. Speculative controller support and parallel wiring are not implemented.

For an accepted cacheable CPU read, launch synchronous RAM lookup and, if the
controller is ready, issue the speculative read at that same edge. Track whether
the memory request was actually accepted. On a hit, drive combinational abort
from the registered RAM tag/valid result early enough to suppress the next
dispatch edge. Preserve the captured request index/tag throughout.

On a miss with an accepted speculative read, wait for that read rather than
issuing another. If speculation was not accepted, use the sequential issue path
after a miss; a hit then needs no abort. Do not clear a valid hit entry simply
because its speculative read was canceled.

Extend control with explicit pending-speculative/lookup-result/response-sent
state. A hit can return data at its normal response edge, but do not return to
CPU-ready until `mem_abort_ack` retires the speculative request. If
`mem_abort_late` arrives, drain the original `mem_done` without refill or another
CPU response. Completion and cancellation must have distinct retirement paths;
neither may be attributed to the next CPU request. A miss completes/refills only
after its normal read completion. Writes retain the sequential invalidation path.

If synthesis cannot close the cache-RAM/tag-compare/abort/dequeue path, define an
extra speculative dispatch-hold cycle and remeasure miss latency, or disable
parallel mode. A registered abort one edge after the comparison is not a safe
substitute for that hold. Do not silently accept late abort as the normal hit path.

### Phase C: parallel verification and performance gate

Use the same byte-memory scoreboard for both modes. Extend the integration tests
with these checks:

| Parallel test | Required result |
|---|---|
| Initialized, idle controller plus cache hit | Hit response at the usual edge; speculative read acknowledged canceled; zero access ACTIVATE/READ commands |
| Idle controller plus miss | One accepted backing read; earlier request launch than the sequential reference; correct refill |
| Controller not request-ready | Lookup still runs; hit issues no read; miss later issues exactly one |
| Refresh stalls and abort/dispatch race | Cancellation still targets the queued read and never cancels maintenance |
| Deliberately delayed abort | Late status; legal read drain; no refill, duplicate CPU response, or subsequent response misassociation |
| Write followed by read | Normal write ordering and byte preservation remain unchanged |
| Changing CPU inputs and coordinated reset | Captured identity remains correct; no late operation survives reset |

Count CPU acceptance-to-response cycles, ACTIVATE/READ commands, accepted memory
requests, early cancellations, and late attempts for identical hit/miss/thrashing
traces in both modes. Verify that queued hit cancellation costs no SDRAM access
commands, misses save the intended launch delay, and refresh deadlines still hold.
No improvement to intrinsic cache-hit latency should be claimed from speculation.

Enable parallel mode only after command-level cancellation tests pass and FPGA
timing closes at the chosen 50 or 100 MHz clock. If reads normally reach ACTIVATE
before cancellation, keep sequential mode: returning cached data quickly does not
make the unnecessary SDRAM access disappear. No abort implementation, parallel
controller simulation, or timing-closure result is claimed; only the standalone
cache's mock-memory cancellation/drain behavior has been verified.
