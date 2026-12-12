# Direct-Mapped Cache Architecture

**Status:** cache implemented with `pram`, unit-tested, and instantiated twice in
the SDRAM MMU for CPU instructions and data. Video bypasses both; CPU hits trigger
opportunistic refresh.
Parallel reads remain mock-tested only. SDRAM abort and FPGA timing closure are pending.
**RTL:** [Direct-mapped cache](direct_mapped_cache.v).
**Implementation:** [Verilog implementation plan](implementation_plan.md).

## 1. Scope and policy

The cache holds one 32-bit word per entry. `ADDR_L` addresses an entry containing
one validity bit (`is_valid`), the 32-bit data word, and the address tag (`ADDR_H`):

```text
entry[ADDR_L] = {is_valid, data[31:0], ADDR_H}
```

There is exactly one possible location for each word, with no associative search.
The required policies are:

| Operation | Cache action | Backing-memory action |
|---|---|---|
| Read hit | Return stored data when valid and tag matches | None in sequential mode; cancel the speculative read in parallel mode |
| Read miss | Replace the indexed entry with the returned word and tag; set valid | Read one aligned 32-bit word |
| Write | Clear the indexed entry's valid bit, regardless of its tag | Forward the write and wait for completion |

This is a **read-allocate, write-invalidate, no-write-allocate** cache. Writes
bypass the cached data, but must still reach backing memory. There are no dirty
bits, cache updates on writes, write-back operations, or eviction transactions.
Repeated conflicts at one index, including thrashing, are accepted behavior.

The memory-facing contract matches the
[SDRAM controller](../sdram/sdram_block.v): 24-bit byte addresses, aligned 32-bit
reads, and 8-bit byte writes. The [MMU bridge](../sdram/sdram_mmu_bridge.v) has
since been repurposed for [CPU/video phase scheduling](../sdram/README.md); its
phase/byte interface adapts to the cache's pulse/32-bit interface internally.
The MMU launches one request per CPU phase and selects the byte after the cache
response. Active-high `cpu_m1` selects the instruction cache for reads; low selects
the data cache. Writes always use the data cache and invalidate the instruction
cache at the same physical index, regardless of `cpu_m1` or tag. Each cache owns
independent tags, data, and validity, so conflicting instruction/data words coexist.
The MMU captures this selection with the request and routes SDRAM completion only
to that cache. Video bypasses both. `CACHE_INDEX_BITS` configures each instance,
both using `PARALLEL_READS = 0`.
The cache's stored/read data width remains 32 bits. An interface requiring 32-bit
writes would need a separate byte-write adapter; it is not part of this baseline.
Section 10 specifies a conditional parallel variant at the controller boundary.

## 2. Address decomposition

Apply the split to the **physical word address**, after MMU/bank translation.
For the existing byte-addressed memory interface, two low bits are byte offsets,
not cache index bits:

```text
physical byte address, ADDR_WIDTH bits
+-----------------------+------------------+-------------+
| ADDR_H: tag           | ADDR_L: index    | byte offset |
| TAG_BITS              | INDEX_BITS       | 2 bits      |
+-----------------------+------------------+-------------+

TAG_BITS   = ADDR_WIDTH - INDEX_BITS - 2
LINE_COUNT = 2 ** INDEX_BITS

ADDR_L    = cpu_addr[INDEX_BITS+1:2]
ADDR_H    = cpu_addr[ADDR_WIDTH-1:INDEX_BITS+2]
read_base = {cpu_addr[ADDR_WIDTH-1:2], 2'b00}
```

For an already word-addressed CPU interface, split its word address directly
into `{ADDR_H, ADDR_L}` and convert to byte addresses at the SDRAM boundary.
Do not discard two additional address bits in that case.

All four byte addresses within a word share one entry and tag. A read returns
the complete containing word, even when the input byte offset is nonzero. This
matches the current SDRAM read contract; extracting a CPU byte or assembling a
read that spans two words is outside this cache.

The initial implementation supports `ADDR_WIDTH >= 4` and
`1 <= INDEX_BITS <= ADDR_WIDTH - 3`, with an integer-representable line count.
Thus both index and tag have at least one bit. Zero-width fields and a one-entry
cache require special generate branches and are not included in the baseline.

## 3. Capacity and storage cost

Changing the balance between `ADDR_L` and `ADDR_H` changes capacity, not the
backing address space. Each additional index bit doubles the number of entries
and reduces the tag width by one bit.

```text
data_capacity_bytes = 4 * LINE_COUNT
entry_bits          = 1 + 32 + TAG_BITS
logical_storage_bits = LINE_COUNT * entry_bits
```

Example configurations for a 24-bit byte address:

| INDEX_BITS | Entries | TAG_BITS | Bits/entry | Data bytes | Logical storage bytes |
|---:|---:|---:|---:|---:|---:|
| 6 | 64 | 16 | 49 | 256 | 392 |
| 8 | 256 | 14 | 47 | 1024 | 1504 |
| 10 | 1024 | 12 | 45 | 4096 | 5760 |
| 12 | 4096 | 10 | 43 | 16384 | 22016 |

`ADDR_WIDTH = 24`, `INDEX_BITS = 8` is the proposed starting configuration:
256 entries and 1 KiB of cached data per instance, or 2 KiB of data across the
instruction/data pair. Logical storage includes validity and tags,
but excludes control registers. Actual FPGA block RAM allocation depends on
available RAM widths/depths and packing; these figures are not resource estimates.

## 4. Read and write sequencing

### Read: sequential baseline

1. Accept the request and capture its complete address, index, and tag.
2. Read only the entry selected by `ADDR_L`.
3. Evaluate `hit = is_valid && (stored_ADDR_H == request_ADDR_H)`.
4. On a hit, return the stored 32-bit word without issuing a memory request.
5. On a miss, clear that entry's valid bit and request `read_base` once.
6. When the memory read completes, store its complete word and the captured tag,
   set valid, and return the same word to the CPU.

An invalid entry always misses, even if its stale tag happens to match. A tag
mismatch also misses. Replacement needs no write-back because the cache never
contains dirty data. The new data and tag must be committed before, or at the
same clock edge as, setting valid; no lookup may see a partially refilled entry.

### Write

1. Accept the request and capture its complete byte address and write byte.
2. Immediately clear `is_valid` at the captured `ADDR_L`. Do not compare tags.
3. Forward the original byte address and byte to memory exactly once. Do not
   align the write address or overwrite the cache's data/tag.
4. Report CPU completion only after the backing write completes.

The whole cached word becomes invalid even when only one byte is written.
A write to an uncached word can also invalidate a different tag sharing its
index. This conservative behavior is intentional and keeps the write path simple.
A later read misses and reloads the current complete word from memory.

### Invalidate without a backing write

`cpu_invalidate` is a third, mutually exclusive CPU-side pulse. While
`cpu_req_ready` is high, assert it with `cpu_addr` to clear that index's validity
regardless of tag. It leaves the cache idle and emits no memory request,
`cpu_done`, or `cpu_hit`. A busy invalidation or one combined with read/write is
rejected and sets `cpu_overflow`, leaving the entry unchanged. Tie it low when
unused. The MMU uses this on its idle instruction cache when the data cache
accepts a write, preserving self-modifying code without a second SDRAM write.

## 5. Transaction and timing contract

Use a blocking cache with **one outstanding CPU operation**, no cache request
FIFO, and no overlap between separate CPU operations. The sequential baseline
finishes lookup before issuing a memory read. The optional parallel variant
overlaps lookup with preparation of that same read, not with another CPU operation.
The CPU or an upstream phase adapter must stall or otherwise obey readiness.

The CPU-facing contract is a pulse interface: assert exactly
one of read/write/invalidate for a clock edge on which request-ready is high.
Capture all payload fields on that edge. Requests while not ready or any
combination of these strobes are rejected and set a sticky overflow/protocol flag.
Rejected writes do not invalidate anything. A held-high strobe is not a
wait-until-ready handshake.

On the memory-facing side, send one read or write pulse only when
`mem_req_ready` is high. Do not leave a strobe high while waiting for completion.
This is not the phase-level API of the current MMU scheduler.
Read completion/refill requires `mem_done && mem_rdata_valid`; writes require
`mem_done` only. The MMU forwards these signals only for CPU-owned memory work.
`cpu_hit` pulses alongside `cpu_done` for a read hit, not a miss or write. There is no
response backpressure or memory error channel in this baseline.

Prefer synchronous RAM for the tag/data array. At acceptance edge E0, launch
the RAM lookup and capture validity. At E1, compare the returned tag with the
captured request tag and, on a hit, present registered data with a one-clock CPU
completion indication. Keep readiness low throughout the response cycle.
Miss and write latency depends on downstream readiness, initialization, refresh,
and memory completion; no fixed memory latency is assumed.

## 6. Physical storage and reset

Although an entry logically contains all three fields, implement tag/data as
one synchronous RAM array and validity as a separate resettable bit vector.
The implemented cache instantiates the existing [pram](../p_memory/pram.v) with
`DATA_WIDTH = 32 + TAG_BITS`, packing each RAM word as `{data, tag}`. Its read
address comes directly from the accepted CPU address, without an extra address
register stage. Resetting every tag/data word can prevent FPGA block RAM inference.

Reset clears all validity bits, pending transaction state, completion outputs,
and the sticky protocol flag. Tag/data RAM contents need not be reset because
invalid entries cannot hit. Do not require a software warm-up or an undefined
power-on RAM value for correctness.

Use one system clock shared with the memory backend. Assert reset as required by
the system and deassert it synchronously to that clock. Coordinate cache and
downstream reset so a canceled operation cannot return a late completion that
is mistaken for a new request. Release the CPU after SDRAM initialization as
required by the memory system. A cache-only reset with downstream work still
outstanding requires a drain/cancellation protocol and is not supported here.

## 7. Ordering and coherence boundaries

- Route only cacheable SDRAM RAM accesses through this cache. MMIO and other
  side-effecting reads must bypass it at the MMU's address-routing boundary.
- Include all physical bank/address identity in the index/tag split. Caching
  an untranslated address would require invalidation when its mapping changes.
- All writes to cached RAM must pass through the MMU's data cache and invalidate
  the instruction cache on acceptance. DMA/debugger/other
  writers need an explicit coherence mechanism before they can be supported.
- The cache must own its downstream completion stream. A shared memory arbiter
  must route completion/data to the issuing master rather than broadcasting
  unrelated `mem_done` pulses into the cache.
- Complete each operation before accepting the next. A read following a write
  therefore cannot observe an old cache word or overtake the memory write.
- SDRAM refresh is not a data modification and does not invalidate the cache.
  The core exports `cpu_hit`; the MMU uses it to request refresh, retaining an
  unaccepted request until ready. The controller's deadline refresh remains a
  backup when hits are absent. Neither source generates cache data completion.

## 8. Conflict example

With the default 256 entries, `ADDR_L = cpu_addr[9:2]` and
`ADDR_H = cpu_addr[23:10]`:

| Byte address | ADDR_L | ADDR_H | Meaning |
|---|---|---|---|
| 0x001234 | 0x8D | 0x0004 | Word A |
| 0x001235 | 0x8D | 0x0004 | Byte 1 of word A |
| 0x001634 | 0x8D | 0x0005 | Word B, conflicting with A |

Starting empty, `read A, read A, read B, read A` gives
`miss, hit, miss, miss`. Alternating A and B continues to miss. Addresses
separated by `4 * LINE_COUNT` bytes have the same index when in range, making
this thrashing pattern expected, not an implementation defect.

A write to `0x001235` invalidates A's complete entry. A write to B also
invalidates that index even when A is resident. Neither write fills the cache.

## 9. Non-goals

Associativity, victim caches, multiword lines, prefetching, write buffering,
write-back, write allocation, hit-under-miss, unaligned multiword assembly,
automatic external-writer coherence, and clock-domain crossing are excluded.
Implementation and verification gates are defined in the linked plan.

## 10. Optional parallel SDRAM integration

### Feasibility and cancellation boundary

A `BRIDGE_abort` input is feasible, but **an instantaneous abort at every SDRAM
phase is not**. The useful first implementation is cancellation of a queued read
before the controller registers its first ACTIVATE command. This can overlap
cache lookup with address capture, decoding, and queueing without touching SDRAM
on a hit. It does not mean that an issued physical SDRAM command can be undone.

The current controller enqueues a request on one edge and can dequeue it on the
next edge when initialized and idle. It has no empty-FIFO fall-through. Dequeue
registers `CMD_ACTIVE`; because commands and `SD_clk` have the documented phase
relationship, SDRAM samples that registered command on the following edge.
Treat the dequeue/command-register edge as the commitment boundary, not the
later pin-sampling edge. Do not shorten a command pulse to attempt cancellation.

| Request phase | Safe action | Cost or restriction |
|---|---|---|
| Accepted but queued, including initialization/refresh stalls | Remove the targeted read before dequeue | No ACTIVATE, READ, or PRECHARGE for this request |
| Abort coincides with its potential dequeue | Abort wins over dequeue/ACTIVATE | This arbitration is essential for one-cycle lookup |
| ACTIVATE already registered; `ST_RCD` | A future active-abort extension could skip READ and close legally | Must honor minimum row-open time, PRECHARGE recovery, and same-bank cycle timing |
| READ registered or burst pending; `ST_READ_WAIT` / `ST_READ_WORD1` | Discard returned data and drain/close legally | CAS/burst activity cannot be rolled back; DQ must not contend with a following write |
| `ST_READ_CLOSE` / `ST_PRECHARGE_WAIT` | Finish legal close/recovery | Do not jump directly to `ST_IDLE` |
| Write accepted or issued | Complete the write normally | Cancellation must never silently lose or partially roll back a CPU write |
| Initialization or refresh itself | Continue normally | Abort applies to the queued read, not these maintenance operations |

The existing `N_ROW` and `N_RP` waits enforce the row-open/close timing. Resetting
the FSM to idle, clearing wait counters, or gating the SDRAM clock is not a safe
abort mechanism. An active abort could shorten some work, but cannot promise an
immediately free controller. It is not required by the initial queued-abort design.

### Proposed abort contract

These signals are a proposal, not ports currently present in `sdram_block`:

| Signal | Direction | Meaning |
|---|---|---|
| `BRIDGE_abort` | Input | One-clock attempt to cancel the sole outstanding speculative read |
| `BRIDGE_abort_ack` | Output | One-clock acknowledgement: the queued read was removed and will never complete |
| `BRIDGE_abort_late` | Output | One-clock rejection: no eligible queued read remains; any accepted active transaction still completes normally |

The cache implements the corresponding `mem_abort`, `mem_abort_ack`, and
`mem_abort_late` sideband when `PARALLEL_READS = 1`. Its default is 0, compatible
with a non-aborting pulse backend when unused abort inputs are tied low. The
phase MMU implements sequential adaptation, with abort inputs tied low. Selecting
parallel mode does not add abort support to the SDRAM controller automatically.

Use this interface only with **one outstanding access on a dedicated controller
request/response stream**. The abort targets that accepted read, not an address
on the live input bus. The existing controller FIFO supports multiple requests,
but an untagged abort must not be used to guess which of several requests to cancel.
Multiple outstanding requests would require explicit transaction identity.

The request and abort strobes are distinct: first accept the read using
`BRIDGE_req && BRIDGE_req_ready`, then attempt cancellation on a later edge.
Do not assert abort together with a new request. Give eligible abort priority
over that read's dequeue, pop it exactly once, and maintain FIFO pointers/counts.
Cancellation must not clear the complete FIFO or interfere with refresh priority.

An eligible attempt produces `BRIDGE_abort_ack`, not `BRIDGE_done` or
`BRIDGE_rdata_valid`. A late/invalid attempt produces `BRIDGE_abort_late`, not
an acknowledgement. The two outcomes are mutually exclusive. A late abort does
not cancel physical work: retain the original completion obligation, finish the
ordinary SDRAM read, and let the cache discard its result. Abort of a write is
rejected without changing the write. Legacy callers must tie the new input low
when the RTL interface is eventually added.

### Integrated timing

Connect the cache's speculative request path to `sdram_block` at the owned
transaction boundary. The current MMU scheduler captures CPU/video ownership
and returns a CPU byte or video word; it does not expose the former pulse FIFO.
The sequential integration preserves that ownership and uses the 32-bit path
before CPU byte extraction. Future speculation must additionally retire canceled
work before releasing the phase.

With a synchronous cache RAM and a combinational comparison of its registered
output, the earliest direct-controller timing is:

| Edge / interval | Cache action | Controller action |
|---|---|---|
| E0 | Accept CPU read, capture metadata, launch RAM lookup; if controller ready, issue the same read speculatively | Enqueue read; an empty FIFO cannot also dequeue it |
| E0 to E1 | Compare returned RAM tag/validity with captured request; drive abort on hit before E1 | Hold queued request until the next dispatch edge |
| E1, hit | Register cached response | Acknowledge cancellation and suppress this read's ACTIVATE |
| E1, miss | Invalidate indexed entry and retain the already accepted read | Dequeue and register ACTIVATE if initialized, idle, and not refreshing |
| E2, miss | Wait for the original read, without issuing a duplicate | SDRAM samples ACTIVATE; normal access continues |

The implemented cache uses this combinational-abort schedule: `pram.q` and
captured validity/tag settle after E0, and the hit response is registered at E1.
These are two rising edges but only one full clock period from acceptance to
registered hit data. Unit tests assert this latency in both modes.

The comparison-to-abort-to-dequeue path must meet setup at E1. Registering the hit
at E1 and only asserting abort afterward is **too late** for this earliest
schedule: ACTIVATE has already been registered. If the path cannot meet timing,
add a defined extra dispatch-hold cycle for speculative reads, or use sequential
lookup. Do not depend on typical SDRAM busy time to make cancellation work.

If the controller cannot accept the speculative read at E0, proceed with lookup
anyway. A hit returns with no memory request or abort; a miss issues one read when
ready. A canceled or completed request must not be mistaken for this deferred case.
Never speculate writes or MMIO reads.

Return hit data at the normal cache-hit response edge, but keep CPU readiness low
until the speculative read has retired through abort acknowledgement or ordinary
completion. A late read must not refill the cache, generate a second CPU response,
or be mistaken for a later miss. The one-outstanding rule therefore remains in
force even after a hit response has been delivered.

### Recommendation and enabling gate

Parallel request preparation is desirable **only if hit cancellation before
ACTIVATE is guaranteed**, including dispatch-edge races and refresh stalls, and
the extra abort path closes timing at the selected system frequency. It can hide
lookup-related request-launch delay on misses while keeping hits free of SDRAM
commands. It does not reduce the cache RAM's intrinsic hit latency.

Speculatively launching ACTIVATE before knowing whether the cache hits is a
different tradeoff: the CPU can still receive hit data promptly, but SDRAM remains
busy closing/draining the unnecessary access. If cancellation is only possible
after that boundary, retain sequential integration unless measured miss-latency
benefits justify the added memory occupancy. Queued-abort RTL, cancellation tests,
and timing closure on the real controller remain prerequisites. The cache-side
cancel/late-drain behavior has passed mock-memory simulation, including proof
that a discarded late result does not refill the cache or create another response.
