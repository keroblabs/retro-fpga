# SDRAM controller: review, fixes, and 100/50 MHz timing analysis

Original review date: 2026-10-13. Original source: [`sdram_block.v`](sdram_block.v), 450 lines, SHA-256 `27e252fae976638a9e45ef2d0319fecb6987130fda7313e03c19b43aaf07acba`. Implementation update: 2026-10-14. Sections 1–6 below preserve the findings and measurements for that original version; their source line numbers and 100.7 MHz analysis are historical.

**Superseded hardware profile (2026-10-19):** the current controller drives two parallel W9825G6KH x16 chips with 32-bit DQ, four DQM pins and burst length 1. The confirmed -6 grade defaults to 100.7 MHz/CAS 2. See the [current hardware and timing reference](README.md#w9825g6kh-hardware-configuration). All Hynix timing tables, two-beat schedules and measurements below describe the earlier x16 implementation. Physical FPGA setup/hold closure still requires measured board delays and post-route reports.

This review covers the file in `rtl/`, rather than the archived controller. Related integration code was inspected in `rtl_dev/apple2_memory.v`, `rtl_dev/mmu/mmu_arbiter.v`, and `rtl_dev/mmu/mmu_cpu_cache.v`. The original review did not change RTL. The subsequent implementation changes and repository regression tests are summarized next.

## Implementation update — 2026-10-14

### Resolution of the original findings

| Finding | Implemented resolution |
| --- | --- |
| F01 | Explicit power-up wait, PRECHARGE ALL, eight spaced initialization refreshes, LOAD MODE with BA=0, and mode wait before dispatching accesses |
| F02 | Refresh priority at each closed-bank idle boundary; timeout subtracts the worst access duration plus two guard clocks from the retention interval; timer rebased on initialization refreshes |
| F03 | Two-entry request FIFO, explicit `BRIDGE_req_ready`, and one acceptance per request assertion; held requests and pulses accepted during initialization/busy/refresh are retained |
| F04 | Registered, one-clock done per completed transaction, with read-valid on read completion; refresh produces neither signal |
| F05 | Explicit same-phase `SD_clk`/CKE contract; first read capture at READ launch + CL + 2; input/output min/max SDC procedure added. Board-specific placement/STA remains outstanding |
| F06 | Read column aligned to the four-byte line regardless of either low bridge address bit; byte writes retain the full address and generate lane strobes internally |
| F07 | OE active for WRITE launch and the following controller clock, then released; idle/refresh drive checked in regression |
| F08 | Explicit asynchronous assertion of reset for command/address/control, datapath, initialization, counters, and queues; synchronous release required by the interface contract |
| F09 | [`sdram_mmu_bridge.v`](sdram_mmu_bridge.v) now schedules video reads in phase 0 and CPU byte accesses in phase 1, captures transaction ownership, selects CPU byte lanes, and reports early phase transitions. See the [phase interface](README.md). |
| F10 | Hynix device profile, frequency-derived ceiling/floor calculations, configurable CAS, clock-based write/mode waits, and refresh budget; exercised at 100/50 MHz |
| F11 | Intentional 16 MiB mapping documented; bank/row/column boundaries tested. Address space remains 24 bits, with upper physical column half unused |
| F12 | Accurate 100 MHz comments, aligned 32-bit read and 8-bit write contract, registered DQM, and Verilog-2005 state constants replacing SystemVerilog enums |

The controller uses **explicit precharge**, rather than auto-precharge, after every read/write. This makes bank closure and refresh legality explicit. It trades some throughput for a simpler, verifiable schedule; no open-row cache or bank interleaving was added.

### Actual device profile

The Hynix manufacturer's [H57V2562GTR series datasheet, Rev. 1.0, pp. 4, 6, 11–13](https://www.farnell.com/datasheets/1382720.pdf#page=11), hosted by Farnell, identifies the -75C profile. It replaces the ISSI example used in the original review.

| H57V2562GTR-75C parameter | Datasheet requirement | RTL default |
| --- | --- | --- |
| Temperature | 0–70 °C | Commercial profile |
| `tCK`, CL=3 / CL=2 | ≥7.5 / ≥10 ns | CL=3 |
| `tAC`, CL=3 / CL=2 | ≤5.4 / ≤6.0 ns | Used by tests/SDC |
| `tOH` | ≥2.5 ns | Used by SDC |
| Command/address/data setup / hold | ≥1.5 / ≥0.8 ns | Used by SDC |
| `tRCD`, `tRP` | ≥20 ns | 20 ns each |
| `tRAS` | 42 ns–100 µs | 42 ns minimum |
| `tRC`, `tRRC` (refresh recovery) | ≥63 ns | 63 ns each |
| `tDPL` | ≥2 clocks | `T_WR_CYCLES=2` |
| `tMRD` | ≥2 clocks | `T_MRD_CYCLES=2` |
| Refresh | 8192/64 ms | `T_REFI_NS=7812`, rounded down |
| Geometry | Four banks, 13 row bits, nine column bits, x16 | Lower 256 columns used |

The two-clock write recovery is particularly relevant at 50 MHz: it becomes 40 ns, rather than shrinking to a one-clock wait after converting an unrelated fixed nanosecond value. Time-based command minima receive one extra guard clock by default. The 655 µs startup wait is retained; it scales with frequency rather than a fixed counter value.

### Revised 100 MHz and 50 MHz schedules

Set `CLOCK_HZ` to the **actual configured controller/SDRAM clock frequency**. Its default is `100_000_000`; for 50 MHz use `50_000_000`. Merely applying a 50 MHz clock to the default 100 MHz configuration is unsafe because it would double the physical refresh interval.

The following values use CL=3 and `TIMING_GUARD_CYCLES=1`:

| Quantity | 100 MHz | 50 MHz |
| --- | --- | --- |
| Period | 10 ns | 20 ns |
| Startup counter | 65,500 clocks | 32,750 clocks |
| ACTIVE → CAS command spacing | 3 clocks, 30 ns | 2 clocks, 40 ns |
| Configured precharge wait | 3 clocks | 2 clocks |
| Configured refresh recovery wait | 8 clocks | 5 clocks |
| Write-recovery minimum | 2 clocks | 2 clocks |
| Refresh retention limit, rounded down | 781 clocks | 390 clocks |
| Worst-access scheduling bound | 15 clocks | 13 clocks |
| Idle refresh launch interval | 764 clocks, 7.64 µs | 375 clocks, 7.50 µs |
| Observed largest refresh gap in core stress | 7.78 µs | 7.74 µs |
| Isolated read acceptance → done/read-valid | 15 clocks, 150 ns | 13 clocks, 260 ns |
| Isolated write acceptance → done | 12 clocks, 120 ns | 9 clocks, 180 ns |
| Sustained read capacity before refresh overhead | 26.67 MB/s | 15.38 MB/s |

Latencies assume an empty queue and no refresh stall. The cache-integrated MMU returns CPU hits after two clocks without an SDRAM read. Video reads add two clocks to core read latency, CPU misses add four, and CPU writes add three. CAS=3 default CPU miss/write/video latencies are 19/15/17 clocks at 100 MHz and 17/12/15 at 50 MHz. A hit schedules refresh without delaying its CPU byte response; a following memory access can wait for that refresh. See the [MMU design timing reference](sdram_mmu_bridge_design.md).

At 100 MHz, an isolated read accepted at E0 is queued at E0, launches ACTIVE at E1 and READ at E4, captures low/high words at E9/E10, launches PRECHARGE ALL at E11, and completes at E15. At 50 MHz the corresponding edges are E0, E1, E3, E8/E9, E10, and E13. The SDRAM samples each registered command on the following chip rising edge, under the specified clock/hold relationship.

For writes, OE is enabled with WRITE and remains enabled through the next controller edge, when the chip samples WRITE. It is then disabled on the following edge, giving a full-period data hold. PRECHARGE waits for both row-active and write-recovery bounds. Completion waits for precharge to finish; the next ACTIVE/REFRESH can only launch at the next idle edge.

Refresh timeout is computed as:

`floor(T_REFI_NS × CLOCK_HZ / 1e9) - MAX_BUSY - 2`.

`MAX_BUSY` covers the slower read/write path from ACTIVE launch through bank closure and the following refresh launch. Requests cannot bypass a due refresh. The two extra clocks provide scheduler margin; the time-based waits also include a separate guard clock. A FIFO full condition backpressures new bridge requests rather than extending the refresh deadline.

### 50 MHz viability and I/O timing

**50 MHz is viable for this SDRAM controller with the 50 MHz parameter configuration.** The command/data regression passes, and the slower clock substantially improves read setup allowance. With the new same-phase clock and capture association:

`read setup allowance before board/FPGA delays = T - tAC(max)`.

For CL=3 this is 4.6 ns at 100 MHz and 14.6 ns at 50 MHz. The tests model 0.4 ns of chip-clock flight, 1.6 ns of registered command/address flight, and 0.6 ns of DQ return delay, preserving next-edge command sampling. These are **test stimulus values**, not assertions about the user's board. The simulated read setup allowances after those clock/DQ delays are 3.6 ns and 13.6 ns before FPGA input/setup/uncertainty.

Both frequency configurations still need output hold checks to ensure freshly registered commands are not consumed on the launching edge. A same-phase clock name alone does not establish that physical relationship. The board must use suitable I/O/clock-output resources and meet the min/max pin constraints. The slow clock improves setup; it does not remove hold requirements.

Default 50 MHz read throughput is about 58% of the 100 MHz configuration, because some nanosecond waits use fewer clocks at 50 MHz while CAS/burst length still use fixed clock counts. CPU/video frequency dividers, VGA pixel timing, and arbiter slot deadlines belong to the surrounding system and must be kept correct if the *entire system clock* changes. Controller verification here does not prove that those other blocks can simply have their clocks halved.

### Integration and constraints

The controller now exposes `DEBUG_refresh` and `DEBUG_active`, forwarded unchanged
by the MMU. Refresh debug is high in `ST_INIT_REFRESH` or `ST_REFRESH_WAIT`, from
command launch through recovery; it covers both runtime refresh sources and
initialization. Access debug is high in `ST_RCD`, `ST_READ_WAIT`, `ST_READ_WORD1`,
`ST_READ_CLOSE`, `ST_WRITE_WAIT`, and `ST_PRECHARGE_WAIT`, from ACTIVATE launch
through normal read/write completion. Both reset low and never overlap. They are
controller status outputs, not extra SDRAM chip pins or abort controls. Refresh
request readiness is not a substitute for an in-progress indication. See the
[MMU debug design reference](sdram_mmu_bridge_design.md).

The direct bridge accepts one transfer per assertion of `BRIDGE_req`; a producer must deassert it for a sampled low clock before the next assertion. Hold address/direction/write byte stable until `BRIDGE_req_ready` indicates acceptance. A request may be queued before `SD_ready`, but the FIFO is finite. A pulse presented while ready is low is not a valid transfer.

External scheduling uses `BRIDGE_refresh_req`, `BRIDGE_refresh_req_ready`, and `BRIDGE_refresh_done`. Acceptance occurs on a rising clock edge with request and ready both high, once per assertion. Hold the request until accepted, then provide a sampled low clock before another request. One external refresh may be outstanding; readiness stays low until initialization completes and while a refresh is pending or recovering. The current read/write finishes first, then the refresh takes priority over queued accesses. The completion pulse follows refresh recovery and never asserts `BRIDGE_done` or read-valid. Reset cancels an outstanding refresh.

Every actual refresh rebases the controller's timer. The automatic deadline remains enabled as backup when cache hits are absent; a request on the timeout boundary shares one refresh. At the direct controller boundary, tie `BRIDGE_refresh_req` low if only automatic refresh is wanted. The MMU no longer exports refresh ports: it drives this handshake internally from the cache's `cpu_hit` pulse and retains an unaccepted request until ready. Misses, writes, and video reads do not generate hit-refresh requests. CPU hit completion does not wait for refresh recovery.

`BRIDGE_wdata` is 8 bits, and there is no external `BRIDGE_wstrb` port. Each write updates exactly one byte at the captured `BRIDGE_address`. Address bit 0 selects the low byte when zero and the high byte when one; bit 1 selects the 16-bit word. The controller duplicates the captured byte onto both SDRAM data lanes and internally generates active-high strobes `2'b01` or `2'b10`. SDRAM DQM is the inverse of these strobes, preserving the other byte. Address and data are queued together, so subsequent input changes cannot alter the selected lane.

Reads ignore `BRIDGE_address[1:0]`, using `base = BRIDGE_address & 24'hfffffc`. Every offset within that line returns the same 32-bit value, with bytes at `base+0` through `base+3` in bits `[7:0]` through `[31:24]`, respectively.

The MMU takes synchronous `cpu_phase`: phase 0 reads a video word directly from SDRAM; phase 1 accesses its CPU cache. Each initialized phase performs one access without enables. Hits issue no read, misses refill only on CPU-owned done plus `BRIDGE_rdata_valid`, and writes invalidate the index and forward the byte. CPU byte extraction follows the 32-bit cache response. Video cannot allocate or evict CPU entries. `CACHE_INDEX_BITS` defaults to 8; speculation is disabled. Old pulse/FIFO ports, access qualifiers, and `FIFO_DEPTH` are removed.

The phase source must hold each phase until `phase_ready` before advancing. An early transition raises sticky `phase_overrun`, but cannot steal the original operation's response or cancel its write. The physical board top must connect the CPU/video buses and physical SDRAM pins, and release CPU/video access after `SD_ready`. Release the SDRAM controller's reset after its input clock and power are stable. No concrete FPGA board top, pinout, clock primitive, or LCD/CPU wait-state integration was supplied; these remain board-integration work, not guessed wiring. Full phase semantics are documented in the [interface reference](README.md).

[`sdram_timing.sdc`](sdram_timing.sdc) defines `constrain_sdram_block`, taking the period, measured clock/command/DQ min/max trace delays, clock uncertainty, and CAS latency. It constrains both directions of the DQ bus and all SDRAM output controls against a same-phase forwarded clock. It has no zero-delay board defaults. Its Tcl syntax and delay equations were checked with stub SDC commands; no FPGA timing netlist was available. The clock/input/output constraint approach follows the [Intel Timing Analyzer documentation](https://www.intel.com/programmable/technical-pdfs/683068.pdf).

The FPGA board script must still supply pin/I/O/load assignments, clock-output and I/O-register placement, reset recovery/removal, any external MMU delays, and post-route setup/hold/unconstrained-path reports. This is the remaining hardware signoff work for F05/F09, rather than an unverified claim that 100 MHz timing has closed.

Reset asynchronously drives INHIBIT, disables CKE and FPGA DQ drive, clears response flags, and cancels requests. Release must be synchronized to `clk`. The controller reinitializes SDRAM; retention of RAM contents through reset is unspecified. The model discards delayed output from an aborted read while preserving storage/open-bank state until precharge, so these reset tests verify safe controller restart rather than physical retention behavior.

### Repository validation

Debug-pin verification update: 2026-10-15. Six MMU cases each complete 290
operations and verify 15 CPU hits without `DEBUG_active`, with `DEBUG_refresh`
asserted at hit-data completion. Miss/write/video phases must show a complete
active window. Sustained misses and a quiet phase exercise timeout refresh; a
continuous initialized-clock watchdog enforces the configured deadline. Largest
MMU debug-observed gaps are 7780 ns for a 7812 ns limit and 3820 ns for 3906 ns.
The independent command/pin model remains a separate SDRAM timing check. No abort
or speculative read cancellation is implemented by these status pins.

Run:

```sh
bash verilog/sdram/tests/run_sdram_tests.sh
```

The suite runs strict Verilog-2005 lint, eight core cases, and six cache-integrated MMU cases. Core coverage includes CAS=2/3, queue depths 1/2/3, refresh/minimum waits, byte lanes, captured payloads, turnarounds, boundaries, and reset. MMU coverage adds mandatory/held phases, independent cache predictions, two-clock CPU hits without SDRAM reads, video bypass, conflicts, indexed invalidation, hit-triggered refresh, no-hit backup refresh, held-request recovery, overrun, and reset. Use `--mmu-only` for this subset. The pin model checks startup, bank state, SDRAM timing, DQM latency, and DQ contention.

When the external host-model sources are present, the real C++ memory model is also compiled against a port-only fixture covering byte writes, captured payloads, and aligned reads. Otherwise the runner explicitly reports a skip. It remains an abstract MMU model, not the physical SDRAM verifier.

All configurations pass. The only combined-test timescale warning is disabled because the Verilog source intentionally leaves simulation timescale to its harness. Verilator 5.045 also reports folded constant-function symbols as unused/undriven; a documented suppression is limited to the elaboration-only helper functions. FSM/datapath width and incomplete-case warnings are not globally suppressed.

---

The remainder is the original pre-fix review, retained as the evidence and rationale for the changes above.

## 1. Findings by priority

P1 means a correctness defect or a requirement that blocks reliable hardware operation. P2 means an integration or robustness issue requiring resolution. P3 means a documentation or maintainability issue. Findings described as conditional depend on the missing board wrapper or the chosen memory part.

| ID | Priority | Finding | Principal source lines |
| --- | --- | --- | --- |
| F01 | P1 | Initialization loads the mode register and refreshes before the first precharge-all | 351–365, 373–401 |
| F02 | P1 | Refresh can be starved indefinitely by reads, writes, or a held request | 199–204, 249–264, 274–319 |
| F03 | P1 | Requests can be silently lost; held reads repeat, and some held writes deadlock | 199–204, 229–235, 274–331 |
| F04 | P1 | `BRIDGE_done` reports refresh as a transaction, stretches under held writes, and disappears for pipelined reads | 190, 305–330 |
| F05 | P1, conditional | Read sampling is incorrect with an unshifted SDRAM clock and lacks worst-case setup margin with a half-period clock shift | 49–74, 369–446, particularly 416–438 |
| F06 | P1 for the inspected cache interface | Reads starting in the upper half of a four-byte line return the two words in the wrong order | 81–85, 231, 426, 429–438 |
| F07 | P2 | FPGA DQ output enable remains asserted after a write completes | 150, 222–235 |
| F08 | P2 | Reset can still issue an old operational command; the command/init-decode registers have no explicit reset | 269–272, 340–365, 369–446 |
| F09 | P2, integration gap | The available MMU interface needs an adapter for readiness, byte writes, read alignment, and request/completion handling | 14–21, 62–73; related MMU files |
| F10 | P2 | Clock, chip timing, temperature refresh policy, and CAS/burst schedules are hard-coded rather than one consistent device profile | 78–101, 105–126, 321–327, 340–365 |
| F11 | P3, design clarification | The mapping accesses 16 MiB and leaves half the column space unused on the named 32 MiB example chip | 23–27, 164, 413, 426 |
| F12 | P3 | Header timing/interface claims are stale; this `.v` file requires SystemVerilog compilation | 1–47, 105–135, 279, 298, 425 |

### F01 — Initialization does not first establish idle banks

The registered initialization decode selects LOAD MODE at countdown `0x0107`. Once the upper countdown byte becomes zero, it selects AUTO REFRESH every eight counts, except that every fourth such slot selects PRECHARGE ALL. Consequently, LOAD MODE and the first three refreshes precede the first precharge.

The observed command launch order at 100 MHz was:

| Relative to LOAD MODE launch | Command | Countdown after command generation |
| --- | --- | --- |
| 0 cycles | LOAD MODE, address `0x0231` | `0x0105` |
| 8 cycles | AUTO REFRESH | `0x00fd` |
| 16 cycles | AUTO REFRESH | `0x00f5` |
| 24 cycles | AUTO REFRESH | `0x00ed` |
| 32 cycles | PRECHARGE ALL | `0x00e5` |

The complete sequence contains one mode-register load, eight precharge-all commands, and 24 refresh commands before `SD_ready`. Subsequent valid-looking commands cannot make an earlier invalid command sequence compliant.

The reference device requires idle banks for LOAD MODE and a precharge-all before initialization refreshes. It permits mode programming before the refresh sequence, **after establishing idle banks**. Thus, placing LOAD MODE before refresh is not itself the defect; missing the first precharge is. See the manufacturer's [initialization and mode-register requirements, pp. 21–25](https://datasheet4u.com/pdf-down/I/S/4/IS42S83200G-ISSI.pdf#page=21).

Replace the countdown bit-pattern decoder with a short explicit initialization sequencer: stable-clock/power wait, PRECHARGE ALL, `tRP` wait, required initialization refreshes with recovery waits, LOAD MODE, mode-programming wait, then ready. Keep BA zero for mode programming. Count delays at command sampling boundaries, including the registered command stage.

The approximately 655 µs countdown already provides ample nominal power-up delay, provided it begins after power and the SDRAM clock are stable. It is not the reason initialization fails. The exact part's startup specification should determine the delay.

### F02 — Refresh is requested but never forced

`refresh_pending` is only considered in `STATE_IDLE`, and only when `BRIDGE_req == 0`. Request priority therefore defeats the comment that refresh is forced periodically. The read pipeline leaves `STATE_PRECHARGE` or `STATE_DONE` directly for another access, bypassing idle entirely. A held write keeps the controller in `STATE_DONE`, where refresh is never considered.

A simulation holding a read request for 9,000 clocks produced 900 ACTIVATE commands, 900 READ commands, 900 read-valid pulses, and **zero runtime refresh commands**. The timer saturated at 755 and pending remained asserted. This was a 90 µs observation; the state transitions show that the delay has no finite upper bound.

The single pending bit also loses the number of overdue refreshes. After a long deferral, issuing one refresh and resetting the timer does not repay the accumulated refresh debt.

Give refresh priority at a safe transaction boundary and backpressure or queue incoming requests. Establish a finite maximum deferral in cycles and verify the resulting refresh count over the full retention window. If postponement is allowed, track debt and service it within the selected device's permitted policy. Start the runtime timer from a known final initialization refresh, rather than letting it expire during initialization.

### F03 — No usable acceptance/backpressure contract

`start_txn` only accepts:

1. Reads or writes in IDLE.
2. Reads in PRECHARGE.
3. Reads in DONE.

There is no request-ready output, accepted pulse, pending-request register, or FIFO. `SD_ready` indicates initialization completion only. A one-clock request in the refresh sequence, activation/CAS waits, or read capture states disappears without being latched. A write in PRECHARGE is also ignored. If that write stays asserted into DONE, the state cannot accept it and cannot return to IDLE until the request goes low: the requester can wait forever for a write that never started.

Conversely, a held read is interpreted as a fresh request each time the controller reaches PRECHARGE. A requester using the conventional “hold request until done” behavior can cause repeated reads and receive no done at all, because the pipeline continually skips DONE.

Directed simulation reproduced both a lost write pulse during the CAS wait and an unaccepted held write introduced in PRECHARGE. With reads held, every ten clocks generated another acceptance.

Choose and implement one contract. A valid/ready handshake is a suitable option: capture address, direction, data, and strobes only on `req_valid && req_ready`; accept each transfer once; preserve a queued transfer while refreshing; return one completion for every accepted transfer. If the existing pulse interface is retained, an adapter must store requests until the controller can actually accept them, with an explicit acceptance signal. Initialization-ready cannot substitute for transaction-ready.

### F04 — Completion is not tied to an accepted transfer

`is_done` is the combinational expression `STATE_DONE || STATE_REFRESH_DONE`.

- Idle refresh produces a `BRIDGE_done` pulse even when no bridge transaction was accepted.
- A held write leaves DONE high until the request drops. In an 80-clock held-write simulation, one write produced 72 clocks with done high.
- A pipelined read finishes capturing data, then skips DONE when another read is present. It produces `BRIDGE_rdata_valid`, but no corresponding `BRIDGE_done`.

A read request pulsed during refresh produced zero acceptances, zero READ commands, zero read-valid pulses, but one done cycle. This combination is especially dangerous for the inspected arbiter: `rtl_dev/mmu/mmu_arbiter.v:79–80,134–141` routes and clears outstanding tags on `mem_done`. Connecting this done signal directly can clear a lost request and mark stale read data as valid.

Generate a registered one-cycle completion pulse for an actual accepted read or write, independently of the next-state choice. Refresh completion must stay internal. Define how read-valid relates to completion; for this MMU, completing a read should make the complete 32-bit word available on that completion cycle.

### F05 — Physical read timing depends on an unspecified clock

The module launches commands and captures DQ on `posedge clk`, but has neither an SDRAM clock output nor a CKE output. An external wrapper can legitimately provide both; none was found connecting this controller to physical SDRAM. Their behavior and phase must therefore be supplied by the integration contract.

The implemented read capture is four and five controller periods after the registered READ command launches. With SDRAM sampling on the same rising edge as the controller, it samples the previous command value, one cycle after launch. For CL=3, the first data word starts changing at the same edge at which the controller captures word zero. The controller captures previous bus contents, then word zero into the upper half.

A read-only CL=3 timing stimulus with distinct word values and a delayed DQ response reproduced this behavior. A half-period clock shift also failed with the reference worst-case access delay. Section 4 gives the equations and results; this finding is conditional because the actual board clock phase is absent.

Specify a forwarded SDRAM clock and a capture strategy, put appropriate registers in FPGA I/O resources, and constrain both directions against the physical clock. Choose phase/capture placement from the measured timing budget. A simple clock inversion cannot be assumed sufficient at 100 MHz.

### F06 — The burst is not aligned to the four-byte cache line

The column uses `req_addr[8:1]`, so SDRAM column A0 equals bridge address bit 1. For burst length two, an odd starting word visits that word and then the preceding even word. The RTL always puts the first word in `BRIDGE_rdata[15:0]` and the second in `[31:16]`.

For example, a read at byte address `0x000002` launches column 1 (`SD_addr = 0x0401`, including auto-precharge). It returns the upper word of the aligned four-byte line first, then the lower word. The inspected CPU cache tags by address `[23:2]` and selects bytes by `[1:0]`, assuming the low-address word is in the low half of `mem_rdata` (`rtl_dev/mmu/mmu_cpu_cache.v:44–60,120–123`). CPU addresses reach the arbiter without clearing those low bits.

For an aligned-line interface, clear address bits `[1:0]` on reads before generating the column, while retaining the original byte selector in the requester. Preserve bit 1 for single-word writes. Alternatively, reorder the returned halves based on the starting word, if that is the intended contract. Verify all four CPU byte offsets, odd columns, row boundaries, and bank boundaries. The reference [burst-order table, p. 26](https://datasheet4u.com/pdf-down/I/S/4/IS42S83200G-ISSI.pdf#page=26) supports the wrap behavior.

### F07 — Write output enable never clears at completion

`oe_write` changes only on reset or acceptance of another transaction. After a write, the FPGA continues driving `sd_data_out` through DONE, IDLE, and refresh. A simulation confirmed `oe_write == 1` after reaching idle.

Under the current single-location write mode and conservative read schedule, a subsequent accepted read clears OE well before SDRAM output begins, so this is not evidence of unavoidable contention during normal write-to-read turnover. Nevertheless, output-enable lifetime is wider than the actual write, complicates reset and bus ownership, and contradicts the comment that the bus is driven only on writes.

Assert OE for a defined write-data window, satisfying data setup/hold and I/O enable/disable delays, and release it afterward. Verify read-to-write and write-to-read contention with a bidirectional model, rather than assuming that a tristate assignment proves safe turnover. `sd_data_out` also retains previous or unspecified data between writes; it is updated together with the WRITE command at line 422, so its external setup timing must be constrained.

### F08 — Reset does not directly control the command stage

The request registers, main state, counters, and ready flag reset synchronously. The initialization decode and command/address block do not have explicit reset branches. When reset is sampled, the command block still evaluates the previous `init_done` and previous main state. Reset asserted while the old state is CMD_CONT can therefore launch a WRITE command while the separate request/OE block disables the FPGA's data driver.

The simulation reproduced `cmd=0100`, `oe=0`, and `init_done=0` immediately after such a reset edge. Whether and on which subsequent edge the chip consumes the command depends on the external clock phase, but the unsafe command is demonstrably generated.

Give the command stage a reset branch that selects INHIBIT, defines safe address/control values, and releases DQ. Reset the initialization decode to its inhibit/wait state. Specify reset pulse width, power/PLL-lock sequencing, and recovery from an interrupted transfer. Synchronize reset release if its source is asynchronous to this clock. A synchronous reset style is acceptable when its external contract is met.

`cpu_data_out`, `sd_data_out`, and most address bits have no reset initialization. Read data before read-valid may legitimately be unspecified; document that and keep the consumer gated. Two-state Verilator simulation cannot prove freedom from power-up X propagation.

### F09 — The MMU mapping in the header is incomplete

The active MMU/top-level interface has a 32-bit read word, one-cycle `mem_rd`/`mem_wr` strobes, an 8-bit write byte, and one `mem_done` input. This controller has a 16-bit write word with two explicit strobes, separate read-valid/done outputs, and initialization-ready. No instantiation of `sdram_block` or a physical board wrapper was found in the available RTL.

The header still describes a 16-bit MMU return/write interface, which does not match those inspected modules. Merely wiring `BRIDGE_req = mem_rd | mem_wr` is unsafe because those pulses can coincide with initialization or refresh.

An integration adapter needs to:

- Hold/queue each MMU request until accepted, including requests arriving during initialization and refresh.
- Align read addresses to four bytes for the cache contract.
- Turn each 8-bit write into a 16-bit payload and correct active byte strobe after address shuffling. One simple payload is `{2{mem_wdata}}`, with `wstrb=01` for address bit 0 clear and `10` for address bit 0 set; keep address bit 1 to select the word.
- Route actual transaction completion and the full read word consistently to `mem_done`/`mem_rdata`.
- Provide SDRAM clock, CKE, pins, I/O standards, and timing constraints.

Address bit 0 is ignored by the controller itself: line 192 is an unused-signal expression, and DQM depends only on latched strobes. This is valid if the caller supplies authoritative strobes; it does not implement the header's claim that address bit 0 directly selects a byte through DQM.

The neighboring C++ model in `rtl_interface/rtl_sdram.cpp` responds to the abstract MMU bus and does not instantiate this RTL, model SDRAM commands, enforce refresh, or check pin timing. Passing MMU co-simulation with that model cannot validate this controller. Its write helper also switches on the low nibble of `mem_wdata` as though it were a lane mask (lines 57–62); byte-write integration testing needs a corrected, independently specified model.

### F10 — Timing and configuration must follow the actual part

CAS and burst values are local constants, but the FSM has exactly three CAS wait states and exactly two data-capture states. Changing the mode constants alone does not change the schedule. Initialization and refresh timing also use literal states/counts rather than a device/frequency configuration.

Select the exact SDRAM part, speed grade, temperature range, and FPGA/board before signoff. Derive time-based waits using `ceil(t_min / T)` and maximum refresh periods using a conservative floor with arbitration margin. Keep requirements expressed directly in clocks when the datasheet specifies them that way. Include separate requirements for activation, row-active time, precharge, write recovery, auto-precharge completion, refresh recovery, and mode programming.

The current normal refresh interval fits the reference retention policy only if refresh is actually serviced promptly. A profile requiring twice the refresh rate cannot use the current timeout, even with an idle bus. Conversely, a slower system clock lengthens the physical refresh interval: the measured idle period requires at least 97.024 MHz to fit the reference average interval. Frequency tolerance belongs in this calculation.

### F11 — Geometry is a deliberate capacity choice, not automatically aliasing

The implemented byte-address space is:

`4 banks × 8192 rows × 256 addressed words/row × 2 bytes/word = 16 MiB`.

The reference x16 device has 512 columns per row. The current column A8 is fixed at zero, so half its 32 MiB capacity is unused. The 23 word-address bits map uniquely; byte selection can use the remaining logical bit in the caller's strobes. The present mapping is not inherently an aliasing bug for that device. Document whether limiting capacity to the Apple's 24-bit address space is intentional.

To use the full device, expand the logical address space or define a deliberate remapping/window. For a different chip with fewer row pins, verify that every row bit is implemented before assuming this mapping remains injective.

### F12 — Documentation and language cleanup

The implementation reads a burst of two 16-bit words and writes one 16-bit location. The header's “Single Word,” “Burst Length: 1,” 16-bit return mapping, and several single-word comments do not describe the implementation. The quoted eleven-cycle read/write latency also conflates state numbering, request acceptance, command launch, read-valid, and completion; see the exact schedules below.

`SD_dqm` is active-high masking: zero enables a byte and one masks it. Calling the mask “active-low” is misleading. DQM has a combinational mux of registered request signals at line 161, rather than a dedicated output register. That distinction matters for I/O placement and timing, though it is not by itself a functional error.

The file uses `typedef enum`, a SystemVerilog construct. Compile it explicitly as SystemVerilog or rename it to `.sv` and update the build. The available generic build scripts do not establish a synthesis/board build for this module. Local lint passes with `--sv --Wall`, but some unused-parameter/signal and incomplete-case warnings are suppressed in the source. Review those suppressions when restructuring the controller; a quiet lint report is not protocol validation.

## 2. Timing assumptions and reference device

The requested frequency is 100 MHz, but this source repeatedly states 100.7 MHz. Both are analyzed:

- 100 MHz: `T = 10.000000 ns`.
- 100.7 MHz: `T = 9.930486594 ns`.

For a concrete example, this review uses IS42S16160G-6 at the ordinary retention temperature range. These reference facts are from ISSI's [Rev. F datasheet, AC table p. 18 and clock relationships p. 19](https://datasheet4u.com/pdf-down/I/S/4/IS42S83200G-ISSI.pdf#page=18), also published at the [manufacturer's datasheet URL](https://www.issi.com/WW/pdf/42-45S83200G-16160G.pdf). The accessible copy is the manufacturer's document hosted by a mirror, not a third-party timing interpretation.

| Reference parameter | Value |
| --- | --- |
| `tCK`, CL=3 | ≥6 ns |
| `tAC`, CL=3 | ≤5.4 ns |
| `tOH` | ≥2.7 ns |
| `tHZ`, CL=3 | 2.7–5.4 ns |
| `tCH`, `tCL` | ≥2.5 ns each |
| Command/address/write-data setup | ≥1.5 ns |
| Command/address/write-data hold | ≥0.8 ns |
| `tRCD`, `tRP` | ≥18 ns each |
| `tRAS` | 42 ns–100 µs |
| `tRC`, refresh recovery | ≥60 ns |
| `tRRD`, `tDPL`/write recovery | ≥12 ns each |
| `tDAL` | ≥30 ns |
| Mode programming | ≥12 ns; allow at least 2 clocks |
| Refresh | 8192/64 ms; elevated-temperature A2: 8192/32 ms |
| Geometry | Four banks, 8192 rows, 512 x16 columns |

These values are an analysis profile, not a declaration that this chip or grade is fitted to the board. The header's “MT48LC16M16 or similar” cannot establish interchangeability. Use the selected part's own limits for final implementation.

## 3. Exact RTL schedules and command timing

### 3.1 Clock-count convention

`E0` is the rising edge accepting a request. Table states and output commands are values **after** that edge's nonblocking assignments. A command generated at `E1` is not automatically sampled by the SDRAM at `E1`. An unshifted chip samples it at the next rising edge; a suitably shifted chip can sample it later in the same controller period. With a consistent clock relationship, the intervals between successive registered commands remain the same.

### 3.2 Read schedule

| Edge | Main state after edge | Command launched after edge | Data/status action at edge |
| --- | --- | --- | --- |
| E0 | CMD_START | NOP, for an idle acceptance | Request latched |
| E1 | RASCAS_DELAY_0 | ACTIVE + row | — |
| E2 | RASCAS_DELAY_1 | INHIBIT | — |
| E3 | CMD_CONT | INHIBIT | — |
| E4 | CAS_LATENCY_0 | READ + column, A10=1 | — |
| E5 | CAS_LATENCY_1 | INHIBIT | — |
| E6 | CAS_LATENCY_2 | INHIBIT | — |
| E7 | READ_DATA | INHIBIT | — |
| E8 | READ_DATA_1 | INHIBIT | Capture low 16 bits |
| E9 | PRECHARGE | INHIBIT | Capture high 16 bits; read-valid high |
| E10 | DONE or CMD_START | INHIBIT | Done high, or accept next read |
| E11 | IDLE, or next RASCAS_DELAY_0 | INHIBIT, or next ACTIVE | — |

Acceptance to read-valid is **9 periods**, or 90.00 ns / 89.37 ns. Acceptance to non-pipelined done is 10 periods, or 100.00 ns / 99.30 ns. A downstream register observing those signals on the same `clk` consumes them on the following rising edge. Sustained pipelined READ-to-READ and ACTIVE-to-ACTIVE spacing is 10 periods.

Those are logical latencies. They do not imply the captured data meets I/O timing.

### 3.3 Write schedule

Writes share E0–E6 with reads, with WRITE and `sd_data_out` launched at E4. At E7 the state becomes PRECHARGE, E8 becomes DONE or accepts a read, and E9 can launch the next ACTIVE. A non-pipelined write returns to IDLE at E9 if the request is low.

Acceptance to normal write done is **8 periods**, or 80.00 ns / 79.44 ns. The shortest write-to-next-read ACTIVE-to-ACTIVE spacing is eight periods; WRITE-to-next-ACTIVE spacing is five periods. Writes do not pipeline into another write.

### 3.4 Refresh schedule

Let R0 be the edge entering STATE_REFRESH:

| Edge | State after edge | Command/status |
| --- | --- | --- |
| R0 | REFRESH | Previous idle NOP |
| R1 | REFRESH_0 | AUTO REFRESH launched; timer cleared |
| R2–R5 | REFRESH_1 through REFRESH_4 | INHIBIT |
| R6 | REFRESH_DONE | `BRIDGE_done=1` despite no bridge transaction |
| R7 | IDLE | INHIBIT |
| R8 | CMD_START, if request remains asserted | Request accepted |
| R9 | RASCAS_DELAY_0 | ACTIVE launched |

The earliest AUTO REFRESH-to-ACTIVE interval is **eight periods**, not six. Therefore, the source comment “60 ns = 6 clocks at 100.7 MHz” is numerically wrong, but the actual next-command spacing still satisfies the reference recovery requirement. Do not report a refresh timing violation based solely on the count of named refresh wait states.

The exposed done signal appears only five periods after refresh command launch. It must not be treated as a general SDRAM-ready indication either.

### 3.5 Command timing results

| Relationship | Actual/minimum RTL spacing | At 100 MHz | At 100.7 MHz | Reference-profile assessment |
| --- | --- | --- | --- | --- |
| ACTIVE → READ/WRITE | 3T | 30.00 ns | 29.79 ns | Meets `tRCD`; about 12 ns nominal margin |
| ACTIVE → next ACTIVE, read pipeline | 10T | 100.00 ns | 99.30 ns | Meets `tRC` and `tRRD` |
| ACTIVE → next ACTIVE, write followed by read | 8T | 80.00 ns | 79.44 ns | Meets `tRC` and `tRRD` |
| WRITE → next ACTIVE | 5T | 50.00 ns | 49.65 ns | Meets write/AP recovery for this profile |
| AUTO REFRESH → next ACTIVE | 8T | 80.00 ns | 79.44 ns | Meets reference refresh recovery |
| READ → following runtime AUTO REFRESH | At least 9T | 90.00 ns | 89.37 ns | Allows read/AP completion |
| WRITE → following runtime AUTO REFRESH | At least 7T | 70.00 ns | 69.51 ns | Allows write/AP completion |
| Initialization REFRESH → next REFRESH or PRECHARGE | 8T | 80.00 ns | 79.44 ns | Spacing sufficient; startup ordering remains invalid |

`STATE_PRECHARGE` emits no PRECHARGE command. A10=1 on READ/WRITE enables automatic precharge. Thus, one state named PRECHARGE does **not** imply only one clock of physical precharge, and it is not automatically a `tRP` violation.

For this profile at either frequency, conservatively round `tRAS` to five periods and both write recovery and `tRP` to two periods. With ACTIVE at command slot 0 and READ/WRITE at slot 3:

- Read AP can begin after the burst's internal completion and row-active minimum, by slot 5; precharge finishes by slot 7.
- Single-location write AP can begin once both row-active and write-recovery requirements are met, by slot 5; precharge finishes by slot 7.
- The earliest next ACTIVE is slot 8 for write-to-read and slot 10 for read-to-read.

This establishes command-level margin for the reference profile. It does not justify shortening the FSM for another part without recalculation. Auto-precharge behavior is defined in the reference [read/write AP timing diagrams, pp. 52–58](https://datasheet4u.com/pdf-down/I/S/4/IS42S83200G-ISSI.pdf#page=52).

At 100.7 MHz, rounding a 60 ns minimum down to six periods yields 59.58 ns and is unsafe. A parameterized implementation must use seven periods for that minimum, even though this implementation's actual eight-period spacing already clears it. Likewise, a 30 ns `tDAL` needs four periods at 100.7 MHz. Rounding write recovery and precharge independently is the safer general approach.

### 3.6 Refresh interval and arbitration budget

The timer is reset on the edge that launches runtime AUTO REFRESH. It takes 755 increments to reach the threshold, another edge to set pending, another to enter REFRESH, and another to launch the next refresh. The measured idle command-to-command interval is therefore **758 periods**:

| Frequency | Idle refresh interval | Additional complete periods before the reference average deadline |
| --- | --- | --- |
| 100 MHz | 7.580000 µs | 23 |
| 100.7 MHz | 7.527309 µs | 28 |

The reference average interval is `64 ms / 8192 = 7.8125 µs`. That gives approximately 232.5 ns / 285.2 ns of nominal additional deferral from the actual idle schedule. This is a useful conservative scheduling budget, not proof of long-term retention: the present FSM can exceed it indefinitely. Device-specific burst-refresh allowances would also need explicit accounting.

At the higher refresh rate, the average becomes 3.90625 µs, so the current timer cannot satisfy it even on an idle bus. A corrected policy must account for frequency tolerance, queued accesses, arbitration overhead, and the worst transaction still in progress when a refresh becomes due.

The timer runs during initialization and does not reset on initialization refresh commands. Simulation showed `refresh_pending=1`, `refresh_timer=755` as soon as ready asserted. With no request, the controller immediately performs a runtime refresh. With a request already high, it starts the request instead. Rebase the timer and expose ready only when the normal acceptance contract is usable.

## 4. SDRAM I/O timing at 100 MHz

### 4.1 Read setup and hold budgets

Define `phi` as the SDRAM sampling edge's delay after the controller edge launching a command, including the clock path to the chip. For a command to be consumed in that period, `phi` must allow command/address/data setup.

For READ launched at E4 and CL=3, word zero begins becoming valid after `E7 + phi + tAC`. The RTL captures it at E8. Ignoring board/FPGA input delay initially:

`read setup allowance = T - phi - tAC(max)`.

The real setup condition is:

`phi + tAC(max) + DQ_return_delay(max) + FPGA_input_delay(max) + FPGA_setup + uncertainty <= T`.

The next data transition must also leave adequate hold time. With the same cycle convention, the ideal available hold is `phi + tOH(min)`; board delay, clock skew, FPGA hold requirements, and uncertainty must be included in the final minimum-delay calculation. Check the first word's output-enable and last word's high-impedance transitions as well as transitions between words.

At a half-period shift:

- 100 MHz: `10 - 5 - 5.4 = -0.4 ns`.
- 100.7 MHz: `9.93049 - 4.96524 - 5.4 = -0.43476 ns`.

These budgets are already negative before adding board propagation or FPGA input setup. Clock inversion alone cannot close the worst-case reference read timing with the current capture edges.

At zero nominal phase, the chip cannot consume the freshly launched command on the launch edge; it consumes the previous-cycle command. This changes the cycle association and makes the present captures early. It is not valid to put `phi=0` into the same-period formula and claim 4.6 ns of margin.

A +2.5 ns chip-clock phase gave correct data in the idealized 100 MHz simulation, leaving 2.1 ns before including input/board/setup delays. That is an illustration, not a recommended PLL setting: the outbound command setup budget must close simultaneously. If command launch and read capture cannot both fit, use suitable I/O registers and an independently placed capture edge, with a defined transfer back to the controller clock.

If capture is moved by `psi` relative to E8, the setup allowance becomes `T + psi - phi - tAC(max)` and the ideal hold allowance becomes `phi + tOH(min) - psi`. Merely adding a whole capture cycle can instead select the next burst word; choose the capture edge inside the actual data eye and adjust word association explicitly.

### 4.2 Command, address, DQM, and write data

Commands and `SD_addr` are registered. Bank comes directly from a request register. DQM is a mux of request registers, and write data passes from `sd_data_out` through the tristate driver. All these paths must satisfy setup and hold at the SDRAM pins.

For same-period command sampling, the approximate outbound setup requirement is:

`FPGA_clock_to_pin(max) + board_signal_delay(max) + SDRAM_setup + uncertainty <= phi`.

The hold requirement uses the next possible signal change, the minimum output and board delays, and the chip's sampling-clock arrival. A zero-delay RTL waveform cannot prove it. Include registered output-enable timing on DQ and the clock waveform's duty cycle, jitter, and minimum high/low pulse widths.

WRITE data is loaded at the same controller edge as the WRITE command. Under an unshifted SDRAM clock, both are sampled on the following edge and have a full nominal period to settle, but minimum-delay hold still needs checking. Under a shifted clock, both must meet the shorter outbound budget above. DQM is stable well before the current write command; reads select `00`, but byte-mask changes and their read-output latency also need verification during transitions.

### 4.3 Required FPGA timing constraints and reports

No `.sdc`, `.xdc`, equivalent board constraints, physical pin assignment, PLL wrapper, or timing report was found in the available project files. Only Verilator was available among the checked HDL implementation tools; there was no FPGA synthesis/place-and-route or STA tool available. Consequently, **there is no measured Fmax, routed setup/hold slack, or verified I/O timing closure in this review**.

For final signoff, the board build needs:

1. The actual FPGA device/package/speed grade, SDRAM part/grade, voltage/I/O standard, and pin assignments.
2. A primary clock constraint of 10.000 ns, or 9.930486594 ns if the intended clock is 100.7 MHz.
3. A forwarded/generated SDRAM clock with its real phase, duty cycle, clock routing, and uncertainty. Model its relationship to the internal capture clock; do not declare these related clocks asynchronous.
4. Maximum and minimum input delays for DQ using chip output timing plus clock/data board propagation and skew. Represent burst-valid and high-impedance limits conservatively.
5. Maximum and minimum output delays for command/address/bank/DQM/write DQ using chip setup/hold and signal-versus-clock board delays. The minimum output delay often needs a negative hold term; omitting minimum constraints omits hold verification.
6. Timing for bidirectional DQ and OE, with input and output registers placed in appropriate I/O resources and board-relevant slew/drive/load settings.
7. Timing for the BRIDGE interface: ordinary related register paths when integrated on the same clock, or explicit external input/output delays if these are real top-level ports. Synchronize reset release according to its source; use a proper handshake/FIFO if bridge inputs come from another clock domain.
8. Post-route maximum/minimum timing reports, clock checks, and an unconstrained-path report. Check internal logic, I/O, and all relevant process/voltage/temperature corners. Both setup and hold must pass.

Do not false-path DQ or apply broad multicycle exceptions just because an SDRAM transaction takes several controller cycles. The chip transfers successive burst words one period apart, and the input capture window is determined by the external clock and data timing. A necessary, accurately modeled exception must preserve that behavior.

### 4.4 Internal FPGA paths to inspect

| Path | Why it matters / implementation guidance |
| --- | --- |
| BRIDGE request/direction → `start_txn` → request registers and OE | Several state decodes combine with live inputs; constrain upstream arrival and inspect enable fanout |
| State/request-write → state register | Transition decode and mux; synthesis may recode the enum, so inspect the mapped path |
| Request address/state → `SD_addr` | Registered row/column mux; preserve output I/O placement |
| State/request-write/init-decode → `sd_cmd` | Registered command mux; pipelined init decode limits combinational depth but does not fix initialization order |
| `refresh_timer` → increment/threshold/enable | Ten-bit arithmetic and saturation; verify mapped carry and enable paths |
| `reset_cnt` → decrement and `init_done` | Sixteen-bit decrement and terminal compare; inspect separately rather than exempting the init logic by assumption |
| Request-write/strobes → DQM pin | Combinational mux after registers; cannot assume a packed output register |
| `sd_data_out`/OE → DQ pin | Output buffer and tristate timing |
| DQ pin → `cpu_data_out` | External read setup/hold is likely more restrictive than the shallow internal logic |
| State → `BRIDGE_done` | Combinational state decode; use a registered completion pulse for interface correctness and simpler timing |

The small counters and registered datapaths make a 100 MHz internal implementation plausible, but assigning an Fmax from RTL depth alone would be speculative. Use the target FPGA's actual placed/routed report to decide whether logic restructuring is necessary.

## 5. Validation performed

### 5.1 Lint

Executed:

```sh
verilator --lint-only --sv --Wall --top-module sdram_block rtl/sdram_block.v
```

Result: exit code 0, no lint warnings reported. Tool: Verilator 5.045 development revision `v5.044-96-g30e6cd909`. Source-level warning suppressions remain in effect.

### 5.2 Directed control/command simulations

The temporary SystemVerilog harness used a 10 ns clock, full unmodified initialization, requests driven away from rising edges, and observations after nonblocking updates. It counted acceptance, pin command launches, read-valid, done levels, and OE.

| Stimulus | Observed result |
| --- | --- |
| Full initialization | One LOAD MODE, eight PRECHARGE ALL, 24 REFRESH; mode and three refreshes precede first precharge |
| Idle refresh interval | Two successive runtime REFRESH launches separated by 758 clocks |
| One read pulse | One acceptance/READ; read-valid at E9, done at E10 |
| Read held 9,000 clocks | 900 acceptances/READs/valid pulses; zero done cycles and zero refreshes; pending=1, timer=755 |
| Write held 80 clocks | One acceptance/WRITE; 72 done cycles; remains in DONE |
| Release held write and return idle | OE still asserted |
| Write pulse during read CAS wait | No write acceptance or WRITE command |
| Read pulse during refresh | No acceptance/READ/read-valid; one done cycle |
| Held write introduced in PRECHARGE | Only original write accepted; replacement write not accepted; stuck in DONE |
| Reset sampled in write CMD_CONT | WRITE launched despite reset; OE clears |
| Read at byte address 2 | READ column 1, address bus `0x0401` |

These are observed reproductions of defects, not a claim that the controller passed a functional SDRAM test suite.

### 5.3 Read capture phase experiment

A separate read-only stimulus sampled commands on a configurable chip clock, scheduled CL=3 data launches, and applied a 5.4 ns clock-to-data delay. It supplied `0x1111` and `0x2222`, using `0xdead` as a distinct previous-bus sentinel. Expected full read data was `0x22221111`.

| Chip rising-edge phase relative to controller | Observed read data | Result |
| --- | --- | --- |
| 0 ns | `0x1111dead` | Captures early |
| +2.5 ns | `0x22221111` | Correct in idealized simulation |
| +5.0 ns | `0x1111dead` | Worst-case DQ arrival is after capture |

The stimulus deliberately isolated read sampling. It was not a complete manufacturer model: it did not validate initialization, storage contents, all timing rules, electrical contention, board delays, FPGA path delays, or voltage/temperature behavior. Its passing phase case is not hardware timing signoff.

Temporary harnesses/logs: `/tmp/apple_fpga_sdram_review/review_tb.sv`, `phase_tb.sv`, `results.log`, and the corresponding build logs. They were compiled using `verilator --binary --timing --sv`, with `--Mdir` under that directory. The harness adds a timescale while the source has none, so the combined build emits a TIMESCALEMOD warning; that warning is unrelated to the reproduced defects. Temporary artifacts are not repository deliverables and may be removed by the environment.

## 6. Recommended implementation and signoff order

1. Establish the physical part and board clock/capture contract, then create the device timing profile and constraints. Reconcile the 100 MHz request with the source's 100.7 MHz assumption.
2. Replace initialization with a legal explicit sequence and safe reset behavior. Keep the existing long startup wait until the actual board's power/clock requirements are established.
3. Implement accepted-request tracking/backpressure, bounded-priority refresh, and transaction-only one-cycle completion. Rebase refresh timing after initialization.
4. Define aligned 32-bit reads and byte-strobed single-location writes, then implement the MMU adapter. Bound OE to the write window.
5. Select the DQ capture edge and I/O register placement using both outbound and inbound setup/hold budgets. Recalculate FSM capture placement and response latency if adding an input stage.
6. Verify with a device-compatible SDRAM model and a scoreboard: all four byte offsets and strobe patterns; banks/rows/column boundaries; randomized requests overlapping refresh; sustained read/write traffic; all read/write turnarounds; and reset during every operational/init state. Assert one completion per accepted request, no refresh-generated completion, bounded refresh deferral, legal command timing, and no DQ contention.
7. Run target-device synthesis and place-and-route. Require complete clock/I/O constraints, nonnegative setup/hold slack across relevant corners, and no unexplained unconstrained paths. Exercise hardware at the intended frequency after those reports pass.

With those changes, the existing conservative command schedule provides a reasonable starting point for 100 MHz. The current implementation cannot be signed off solely from its cycle comments, lint result, or abstract MMU simulation.
