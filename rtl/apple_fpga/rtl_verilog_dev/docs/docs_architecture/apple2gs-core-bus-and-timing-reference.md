# Apple IIgs ROM 03 Core Bus and Timing Reference

**Project:** Apple FPGA  
**Architecture target:** Apple IIgs ROM 03 motherboard  
**Document role:** CPU/motherboard bus, clock, wait-state, slot-timing, and DMA timing reference  
**Status:** Phase 1 foundation reference  
**Implementation branch:** `architecture-review`

---

## 1. Purpose

This document defines the motherboard-side timing contract between the Apple IIgs ROM 03 architecture and the 65C816 CPU.

It establishes:

- the timing domains that exist in the real IIgs;
- which CPU accesses are fast and which are synchronized to the 1.024-MHz Apple II side;
- how the project intentionally differs from the physical motherboard for ordinary `$E0/$E1` RAM;
- how `$C0xx` motherboard I/O accesses are timed;
- how expansion-slot PH0 timing differs from the 65C816 PH2 clock;
- how RDY, IRQ, NMI, RESET, and DMA interact with bus timing;
- the timing boundary expected from the future accurate 65C816 Verilog core;
- how the existing FPGA SDRAM/video arbitration relates to, but must not be confused with, authentic Apple slot timing.

This document is a system timing reference. It does not duplicate the full 65C816 data sheet, the complete I/O register map, or the detailed Slotmaker decode.

---

## 2. Scope and Governing Decisions

### 2.1 ROM 03 only

The implementation target is the ROM 03 Apple IIgs motherboard.

Earlier FPI-based boards are not implementation targets. Apple documentation that uses FPI terminology may still describe bus behavior shared by the IIgs family; where ROM 03 substitutes CYA, this document treats CYA as the target motherboard controller.

### 2.2 External accurate 65C816 core

The 65C816 itself will be supplied as an accurate Verilog block.

The project assumes that core correctly implements:

- instruction timing;
- address/data sequencing;
- native and emulation modes;
- VP/VDA/VPA or equivalent bus-status behavior exposed by the selected core;
- IRQ/NMI/RESET recognition;
- RDY-compatible cycle extension;
- static-clock stopping required for DMA integration.

This document specifies what the motherboard must do around that core.

### 2.3 Project memory timing decision

The project does **not** implement physically distinct fast and slow RAM.

All ordinary system RAM is backed by the FPGA memory subsystem/SDRAM.

The locked implementation policy is:

- ordinary RAM accesses use the FPGA memory-controller timing;
- ordinary `$E0/$E1` RAM accesses are **not** stretched to 1.024 MHz;
- `$E0/$E1` mapping, shadowing, aliasing, and video meaning remain architecturally correct;
- optional `$E0/$E1` wait-state support may be added later only if compatibility testing demonstrates a need.

This differs deliberately from the real ROM 03 motherboard, where `$E0/$E1` belong to the Mega II slow side.

### 2.4 Authentic peripheral timing decision

The project **does** reproduce authentic slow-side timing where a peripheral or expansion-bus contract depends on it.

In particular:

- motherboard `$C0xx` I/O accesses use authentic IIgs slow-I/O synchronization except documented fast-side exceptions;
- external/logical slot cycles use Apple II/IIgs PH0-compatible timing;
- RDY behavior is honored for slot/peripheral wait states;
- DMA acquisition/release follows the IIgs slot-bus timing contract;
- timing-sensitive device state machines such as IWM, paddles, serial, ADB, and video timing use real elapsed hardware time, not a CPU-instruction count.

Software or firmware is not expected to set the entire machine to 1 MHz before every ordinary I/O access.

---

## 3. Timing Domains

The project must keep the following timing concepts separate.

### 3.1 FPGA system clock

The current design uses a high-frequency FPGA system clock (currently approximately 100.7 MHz) for:

- SDRAM controller logic;
- internal state machines;
- clock-domain synchronization;
- video pipeline control;
- bus arbitration;
- generated clock enables.

This is an implementation clock and is not an Apple-visible motherboard clock.

### 3.2 65C816 PH2 timing

The real IIgs 65C816 PH2 clock is variable.

Apple documents several cycle classes:

| Real IIgs CPU cycle | Approximate PH2 low | Approximate PH2 high | Approximate period |
|---|---:|---:|---:|
| Normal fast cycle | 140 ns | 210 ns | 350 ns |
| Extended refresh cycle | 140 ns | 560 ns | 700 ns |
| First / isolated synchronized slow cycle | ~140 ns | synchronization-dependent | ~1.5 µs average |
| Consecutive slow cycles | 140 ns | ~840 ns | ~980 ns |

The exact physical refresh-cycle behavior is a DRAM-era motherboard characteristic and is not required merely because the FPGA uses SDRAM. The architecturally important points are:

- normal CPU operation is approximately 2.8 MHz;
- a slow-side access may extend an individual CPU cycle until it is aligned to PH0;
- consecutive slow accesses then proceed at the 1.024-MHz-side cadence.

### 3.3 Expansion-slot PH0

The expansion-slot PH0 clock is the Apple II-compatible approximately 1.024-MHz timing reference.

PH0 is **not** the same as the 65C816 PH2 clock on the IIgs.

A CPU instruction may therefore contain:

- fast PH2 cycles;
- one synchronized slow PH2 cycle;
- further fast PH2 cycles.

Accessing a slow peripheral does not imply that the entire instruction or all later instructions execute at 1 MHz.

### 3.4 7M and Q3 compatibility clocks

The physical IIgs slot environment also provides Apple II-family timing signals including 7M and Q3.

They are relevant to:

- expansion-card bus timing;
- data-bus turnaround;
- latching of selected compatibility signals;
- exact Slotmaker/slot-interface behavior.

The detailed phase relationships belong in
`apple2gs-expansion-slots-slotmaker-reference.md`,
but this document treats these clocks as authentic slot-interface timing resources.

### 3.5 VGA pixel clock

The project video output uses a 25.175-MHz VGA pixel clock for 640×480@60 output.

This clock belongs to the project renderer and is not an Apple IIgs CPU/slot timing source.

### 3.6 Hardware-time peripheral clocks

Peripheral state may use dedicated clock enables derived from the FPGA system clock.

Examples:

- paddle RC-equivalent timing;
- IWM bit-cell timing;
- SCC baud-rate clocks;
- ADB protocol timing;
- RTC timing;
- scan-line timing.

These must preserve the real elapsed-time behavior even when CPU/memory accesses are accelerated.

---

## 4. Do Not Conflate Internal FPGA Arbitration with Slot PH0

The current memory design time-divides SDRAM access between CPU and video using the project `cpu_clk` phase:

- one phase is used for CPU-side SDRAM work;
- the other phase is available for video fetch work.

That design is documented in
`docs/docs_design/apple2_memory_design.md`.

This is an **FPGA memory-arbitration mechanism**.

It is not, by itself, the authentic Apple IIgs expansion-slot PH0 waveform.

The architecture therefore requires two separate concepts:

```
FPGA SDRAM arbitration
    CPU phase / video phase
           |
           +---- implementation-only memory scheduling

Authentic Apple slot timing
    PH0 / 7M / Q3 / selects
           |
           +---- CPU/peripheral compatibility contract
```

The implementation may derive both from a common high-frequency clock, but later RTL and verification must not assume that an internal video-memory phase automatically satisfies physical slot timing.

---

## 5. CPU Bus Contract

### 5.1 Address and data

The motherboard interface must support:

- 24-bit logical CPU address;
- 8-bit data transfers;
- read/write qualification;
- a transaction-complete / ready indication to the CPU core;
- CPU-visible data held valid for the required completion point.

The current project exposes `cpu_addr[23:0]`, `cpu_din[7:0]`, `cpu_dout[7:0]`, `cpu_rw`, and `mem_ready`. These are current RTL signals, not mandatory names for the final CPU-core wrapper.

### 5.2 Bus-cycle completion

A CPU cycle completes only when the selected motherboard resource has satisfied its timing contract.

Examples:

- ordinary cached/SDRAM memory: complete when FPGA memory data is ready;
- fast-side motherboard register: complete without a 1.024-MHz synchronization penalty;
- slow-side `$C0xx` register: complete only after the bus controller has placed that access in the appropriate PH0-compatible slow cycle;
- external slot with RDY asserted: remain extended until RDY is released according to the slot timing rules.

### 5.3 CPU clock generation versus wait-state control

The final implementation may integrate the 65C816 core in either of two equivalent ways:

1. vary/extend the effective PH2 cycle presented to the CPU core; or
2. run the core from a higher internal clock and use clock enable / ready logic to reproduce the same externally visible bus completion timing.

The verification requirement is the observable bus contract, not a particular FPGA clock-generation technique.

---

## 6. Fast CPU/Memory Cycles

### 6.1 Project behavior

Ordinary system-memory accesses use the FPGA memory subsystem.

There is no project-level classification of physical RAM chips as fast RAM versus slow RAM.

The timing controller may stall the CPU for actual SDRAM latency or cache misses, but such stalls are implementation latency rather than Apple slow-side synchronization.

### 6.2 `$E0/$E1`

The real IIgs asserts the slow-side select for ordinary accesses to banks `$E0/$E1`.

The project deliberately does not reproduce that latency.

Therefore:

- ordinary `$E0/$E1` reads/writes use normal FPGA memory timing;
- no 1.024-MHz synchronization is inserted merely because the address is in `$E0/$E1`;
- the memory controller must remain structured so an authentic slow-cycle compatibility mode can be added later.

### 6.3 Consequence for external compatibility signals

On the real motherboard, `/M2SEL` also tells expansion hardware that a valid Apple II slow-side address is present.

If a future physical-slot compatibility goal requires cards to observe authentic `$E0/$E1` `/M2SEL` / M2B0 behavior, the project cannot simultaneously present a non-synchronized fast `$E0/$E1` cycle as though it were an authentic slow cycle.

Therefore an eventual **full physical-slot compatibility mode** may need to enable the optional `$E0/$E1` wait-state path together with authentic `/M2SEL` timing.

For the current architecture target, accelerated ordinary `$E0/$E1` memory is the locked default.

---

## 7. Slow-I/O Classification

### 7.1 Real IIgs rule

Apple describes `/M2SEL` as the enable for the 1-MHz side.

On real hardware it is asserted for:

- accesses to internal slow-side I/O;
- accesses to expansion-card slots;
- accesses to slow-side RAM;
- shadowed video writes.

The project intentionally changes only the ordinary-memory portion of this rule.

### 7.2 Project rule

For this FPGA:

```
CPU access
   |
   +-- ordinary RAM/ROM --------------------> normal FPGA memory timing
   |
   +-- ordinary $E0/$E1 RAM ---------------> normal FPGA memory timing
   |
   +-- authentic fast-side I/O -------------> fast register timing
   |
   +-- authentic slow-side $C0xx I/O -------> synchronize to PH0
   |
   +-- external slot I/O/ROM cycle ---------> authentic slot timing
```

### 7.3 Confirmed fast-side I/O exceptions

Apple Technical Note #68 identifies at least the following accesses as wholly fast-side and therefore not subject to normal slow-I/O synchronization:

- `$C035` SHADOW access;
- `$C036` CYA/SPEED access;
- `$C037` DMA bank register access;
- read of `$C02D` Slot ROM select;
- read of `$C068` State Register;
- expansion-card ROM areas configured to use internal ROM rather than the external slot ROM.

This list is a confirmed foundation, not necessarily the final exhaustive table.

The authoritative per-address timing table will be completed when
`apple2gs-io-register-reference.md`
is built.

### 7.4 I/O shadowing

The IIgs can alter the bank in which the `$C0xx` I/O space is decoded through its documented shadow/state controls.

Timing classification follows the **selected hardware resource**, not merely the textual bank number.

The full mapping belongs in
`apple2gs-memory-reference.md`
and
`apple2gs-io-register-reference.md`.

---

## 8. CYA Speed Control

### 8.1 CYAREG `$C036`

ROM 03 uses the CYA register at `$C036`.

The documented speed bit is:

- bit 7 = 0: slow system speed;
- bit 7 = 1: fast system speed.

Other CYAREG bits include disk-motor-on detection and shadow-related control and will be specified in the I/O-register reference.

### 8.2 Global slow mode versus per-access synchronization

These are different mechanisms.

**Global slow mode** deliberately runs the system at the Apple II-compatible slow rate.

**Per-access synchronization** occurs automatically when a fast-running CPU accesses a slow-side peripheral.

Therefore software does not normally perform:

```
set global slow
access $C0xx
restore global fast
```

for each I/O operation.

The motherboard controller performs the per-cycle synchronization.

### 8.3 Disk motor-on speed effects

The real IIgs can force slow operation in response to selected disk-slot motor-on detection settings.

That behavior is part of authentic CYAREG/IWM/slot interaction and must be reproduced if the associated feature is enabled.

Detailed semantics belong in the CYA/I/O and IWM references.

---

## 9. Slow-Cycle Synchronization

### 9.1 First slow cycle

If the CPU is running fast and begins a slow-side access, the CPU side must wait until it is synchronized to the 1.024-MHz PH0 domain.

Because the access may begin at an arbitrary point relative to PH0, the first slow cycle has variable extension.

Apple reports an average isolated slow-cycle period of approximately 1.5 µs.

### 9.2 Consecutive slow cycles

Once synchronized, consecutive slow accesses proceed at approximately one PH0 cycle each, approximately 980 ns per cycle.

### 9.3 FPGA implementation requirement

The FPGA does not need to recreate analogue clock skew or the exact original gate topology.

It does need to reproduce:

- the PH0-compatible access window;
- the slower completion cadence;
- proper ordering of read/write side effects;
- correct RDY interaction;
- correct slot select timing;
- stable data at the CPU completion point.

A high-frequency system-clock state machine is an acceptable implementation.

---

## 10. Expansion-Slot Timing

### 10.1 PH0 is the slot timing reference

A physical expansion card sees the approximately 1.024-MHz PH0 clock.

The CPU PH2 waveform may be fast, slow, or stretched and must not be assumed to equal PH0.

### 10.2 Data-bus use

On the original Apple II/IIgs slot bus:

- PH0 low is associated with system/video-side use of the shared data path;
- PH0 high is the CPU/slot transfer half-cycle.

For a future physically compatible slot implementation, the FPGA must present the same externally observable bus-turnaround behavior even though internal VGA video data does not need to traverse the physical slot data bus.

### 10.3 Data-bus turnaround

Apple recommends allowing approximately 30 ns after PH0 rises before an expansion card actively drives read data, to avoid a bus fight with system buffers.

Card data should be removed promptly when PH0 falls.

A full motherboard PCB with real slots must reproduce the required buffer direction/enable timing.

### 10.4 Slot select signals

Detailed timing of:

- `/DEVSEL`;
- `/IOSEL`;
- `/IOSTRB`;
- slot ROM selects;
- `/INH`;
- other Slotmaker outputs

belongs in
`apple2gs-expansion-slots-slotmaker-reference.md`.

This document requires that those signals be generated relative to authentic PH0-compatible slot cycles rather than directly from an arbitrary fast CPU cycle.

---

## 11. `/M2SEL` and M2B0

### 11.1 `/M2SEL`

On the real IIgs, `/M2SEL` identifies a CPU/DMA access synchronized to the 1-MHz Mega II side.

For external-card purposes it can be treated as an extension of the Apple II address qualification.

The project must reproduce authentic `/M2SEL` behavior for slow I/O and slot cycles that require it.

The deliberate accelerated `$E0/$E1` memory policy is the exception described in §6.

### 11.2 M2B0

M2B0 conveys the low bit of the CPU/DMA bank identity to the 1-MHz side for specific bank-$01/$E1 and shadowed accesses.

On original hardware it is only exposed on slot 3.

Its exact timing and slot visibility belong in the future slot reference.

If the project implements a fully physical slot-3-compatible interface, M2B0 must follow the documented ROM 03 behavior for all cycles that the project claims to reproduce authentically.

---

## 12. RDY / Wait-State Behavior

### 12.1 Purpose

Expansion hardware may assert RDY to delay completion of a CPU cycle until data is available or an output has been accepted.

The CPU must continue the current bus transaction until RDY is released.

### 12.2 Safe slot timing

Apple specifies that slot hardware should change RDY only in safe PH0-aligned windows.

Technical Note #68 states that RDY should be stable at least approximately 60 ns before the falling edge of PH0 when it is intended to affect the following CPU cycle.

### 12.3 FPGA CPU-wrapper requirement

The future 65C816 wrapper must provide a way for the motherboard/slot controller to:

- hold the current CPU transaction;
- preserve the full logical address while held;
- preserve write data and direction;
- prevent duplicate side effects;
- complete the access once RDY is released.

If the selected CPU core exposes an explicit RDY input, the wrapper may use it directly.

If it exposes only clock enable, the wrapper must emulate equivalent bus behavior.

### 12.4 Internal peripherals

An internal FPGA register should not assert arbitrary additional waits unless:

- the authentic device requires them;
- a peripheral protocol exposes the delay to software;
- or the current FPGA implementation genuinely cannot complete the access without stalling.

Normal MCU service latency must never be passed directly through as a CPU RDY stall.

---

## 13. Interrupt and Reset Timing

### 13.1 CPU inputs

The 65C816 has separate active-low inputs for:

- `/IRQ`;
- `/NMI`;
- `/RESET`.

Ordinary IIgs maskable interrupt sources are aggregated by motherboard logic onto `/IRQ`.

`/NMI` remains a separate path.

### 13.2 Slot electrical timing

Apple documents these signals as sampled by the CPU on a PH2 falling edge.

For expansion-slot sources, Apple recommends that the signal be valid approximately 60 ns before PH0 falls so that PH0/PH2 skew cannot cause a missed immediate recognition.

A physical-slot implementation should reproduce this timing contract.

### 13.3 FPGA interrupt aggregation

Internal FPGA peripherals do not need to reproduce open-collector analogue wiring internally.

They do need to reproduce logical behavior:

```
irq_to_cpu = OR(all enabled/pending maskable sources)
```

with active-low conversion at the CPU-core boundary as appropriate.

The detailed source/enable/clear semantics belong in
`apple2gs-interrupt-dma-reference.md`.

### 13.4 Vector pulls

The IIgs has documented special behavior during interrupt vector fetches.

The motherboard must preserve ROM/vector mapping semantics and the documented DMA/vector-pull interaction.

Detailed address behavior belongs in the memory and interrupt/DMA references.

---

## 14. DMA Bus Timing

DMA is not an undefined future timing mechanism; Apple specifies its slot-bus acquisition rules.

### 14.1 `/DMA`

A slot card asserts active-low `/DMA` to suspend the CPU and take control of the system bus.

The 65C816 is static while stopped and may remain suspended for the duration required by the DMA master.

### 14.2 Acquisition/release window

Apple specifies that `/DMA` should be asserted or deasserted within approximately 100 ns after PH0 falls.

The DMA master should then drive its address shortly afterward, with the address stable no later than approximately 120 ns after PH0 falls.

These are physical slot-interface requirements for a full motherboard implementation.

### 14.3 DMA bank

The high address bank for slot DMA is supplied through the DMA bank register at `$C037`.

The detailed register semantics belong in the I/O and interrupt/DMA references.

### 14.4 1-MHz-side DMA

If DMA is initiated while the machine is synchronized to the slow side, the real IIgs remains slow for the DMA interval.

Apple recommends initiating DMA while the machine is at 1 MHz.

For this project, a physical-slot-compatible DMA implementation must preserve the externally visible bus rules even though ordinary FPGA memory itself is fast.

### 14.5 DMA and accelerated `$E0/$E1`

The project's ordinary CPU `$E0/$E1` acceleration does not grant a physical slot DMA master permission to ignore the authentic slot/DMA protocol.

DMA accesses are controlled by the dedicated DMA/slot bus state machine.

### 14.6 Documented vector-pull anomaly

Apple documents a DMA edge case in which a DMA access to Language Card space can read ROM instead of RAM if DMA begins while the CPU is performing an interrupt vector pull.

This is authentic observable IIgs behavior.

Whether the FPGA reproduces the anomaly exactly or provides a documented compatibility choice will be decided in
`apple2gs-interrupt-dma-reference.md`;
it must not be silently ignored.

---

## 15. Reset and Initial Timing State

### 15.1 Register reset policy

Motherboard register reset values must follow documented ROM 03 hardware behavior wherever documented or firmware-critical.

Where a bit/register has no reliable documented reset value and no demonstrated compatibility dependency, the project default is zero.

### 15.2 CYAREG

The documented firmware map defines CYAREG bit 7 as the slow/fast selection.

The exact power-on/reset value and motor-detect bit state must be taken from the authoritative ROM 03 register/reset documentation when the I/O-register reference is completed.

No alternate value should be invented in this document.

### 15.3 Bootstrap-ROM reset state

An **external reset enters bootstrap mode**.

Bootstrap mode performs two related actions:

- enables the small bootstrap-ROM read overlay at the normal 65C816 ROM logical addresses used by reset/vector/bootstrap code;
- enables the ROM-load write gate that permits stores to the ROM 03 logical range to update its underlying SDRAM backing store.

The bootstrap ROM is therefore **banked with the ROM 03 address space from the CPU perspective**. The 65C816 does not switch to a special bootstrap address map; the memory controller changes the backing source.

The required ordering is:

1. external reset asserts;
2. motherboard state is reset;
3. bootstrap-ROM overlay is enabled;
4. ROM-load write gate is enabled;
5. reset is released to the 65C816;
6. reset-vector and bootstrap instruction reads are served from bootstrap BRAM at their normal ROM logical addresses;
7. bootstrap code uses the storage-controller raw-read path to obtain the ROM 03 image;
8. bootstrap code stores those bytes to the normal ROM 03 logical addresses;
9. the memory controller translates those writes to the underlying SDRAM ROM backing store;
10. after the complete image is loaded and validated, the write gate is disabled;
11. the bootstrap read overlay is disabled;
12. subsequent ROM reads are served from SDRAM.

The two disable operations must form a controlled handoff. The CPU must never execute with the bootstrap overlay disabled while the SDRAM ROM image is incomplete.

The bootstrap BRAM itself is never writable through the CPU ROM path.

### 15.4 ROM access and protection after bootstrap

After bootstrap handoff, ROM-space accesses are normal memory-controller transactions to the SDRAM-resident ROM 03 image.

They may therefore be subject to ordinary SDRAM/cache completion latency, but they are **not** accesses to the small bootstrap ROM.

Normal ROM writes are blocked/ignored according to the architecture's read-only policy.

The ROM-load write gate is a privileged bootstrap state and must not remain asserted during ordinary IIgs execution. It is separate from, and must not be implemented by overloading, any authentic IIgs/compatibility `ROMWRT` control.

A future explicit debug/programming feature may reopen a ROM-write path only if documented as a project extension; it is not part of authentic ROM 03 operation.

### 15.5 Slot timing after reset

The slot clock domain must continue to provide stable PH0-compatible timing independently of whether the CPU is currently executing fast or slow cycles.

---

## 16. Relationship to Existing FPGA Design

### 16.1 Current SDRAM controller

`docs/docs_design/apple2_memory_design.md` currently defines:

- approximately 100.7-MHz internal logic;
- `cpu_clk` as a phase indicator rather than a separate asynchronous clock domain;
- video ownership during one phase;
- CPU ownership during the other;
- `mem_ready` for real SDRAM completion latency.

This remains a valid implementation framework.

### 16.2 Required evolution

The architecture requires the future integration layer to add or formalize:

- classification of CPU accesses as fast or authentic slow-I/O;
- a stable PH0-compatible slot timebase;
- slow-cycle alignment state;
- RDY input from the slot/peripheral environment;
- external-slot select timing;
- DMA bus takeover;
- IRQ/NMI aggregation;
- documented fast-I/O exceptions;
- reset-controlled bootstrap-ROM overlay selection at normal CPU ROM addresses;
- bootstrap-only ROM-load write gating into the SDRAM ROM backing store;
- SDRAM-backed ROM 03 mapping after bootstrap handoff;
- bootstrap raw-storage access independent of ProDOS/normal slot firmware.

### 16.3 `mem_ready` versus authentic wait state

These concepts must remain distinguishable:

- `mem_ready` may stall because SDRAM/cache work is not complete;
- a slow-I/O wait exists because authentic IIgs timing requires synchronization to PH0;
- RDY may stall because an external peripheral requested more time.

They may eventually feed a common CPU `ready`/clock-enable mechanism, but verification should be able to identify the reason for each stall.

### 16.4 Video reads

The project video engine may continue to fetch framebuffer data according to
`docs/docs_design/apple2_video_design.md`
and the existing SDRAM arbitration scheme.

The video engine does not require the CPU to be slowed to reproduce original Mega II memory contention.

---

## 17. Proposed Bus-Control Classification

A future bus timing controller should make an early classification for each CPU transaction.

Conceptually:

```
                         +--> ordinary memory ------> FPGA memory completion
                         |
CPU address/decode ------+--> fast-side register ---> immediate/fast completion
                         |
                         +--> slow motherboard I/O --> PH0 synchronize --> complete
                         |
                         +--> external slot cycle ---> PH0 + selects + RDY --> complete
                         |
                         +--> DMA active ------------> CPU suspended
```

The exact module partition is a design decision.

The architectural classification is mandatory.

---

## 18. Verification Requirements

The bus/timing implementation should eventually include tests for at least the following.

### 18.1 Fast memory

1. Ordinary RAM accesses are not artificially forced to 1.024 MHz.
2. Ordinary `$E0/$E1` RAM accesses use the normal FPGA memory path.
3. Actual SDRAM latency can still stall the CPU correctly.
4. Read/write side effects occur exactly once across a memory stall.

### 18.2 Slow I/O

5. A fast-running CPU accessing a slow `$C0xx` register is aligned to PH0.
6. The first isolated slow access shows the synchronization delay.
7. Consecutive slow accesses proceed at the slow-side cadence.
8. Software does not need to toggle CYAREG around each I/O access.
9. Slow register side effects occur once at the architecturally correct cycle.

### 18.3 Fast-I/O exceptions

10. `$C035`, `$C036`, and `$C037` do not receive the normal slow-I/O wait.
11. reads of `$C02D` and `$C068` follow the documented fast-side behavior.
12. internal-ROM slot firmware accesses that bypass external slot hardware do not accidentally receive external-slot timing.

### 18.4 Slots

13. PH0 remains stable and independent of fast CPU PH2 timing.
14. slot select signals are asserted only in their valid PH0 window.
15. external read data is sampled in the correct phase.
16. write data is stable for the required slot interval.
17. an asserted RDY extends the current CPU transaction without repeating its side effect.
18. release of RDY allows that same transaction to complete.

### 18.5 Interrupts

19. all enabled maskable sources aggregate to the single CPU `/IRQ` input.
20. `/NMI` remains separate.
21. physical-slot IRQ/NMI timing meets the PH0 setup contract.

### 18.6 DMA

22. CPU execution stops when a valid DMA takeover occurs.
23. DMA address/data ownership is exclusive.
24. `$C037` supplies the expected DMA bank.
25. assert/deassert and address timing meet the documented PH0 windows.
26. CPU resumes cleanly after DMA release.
27. DMA does not corrupt the internal VGA/video-fetch state.

### 18.7 Project-specific policy

28. accelerated `$E0/$E1` behavior is explicitly tested as the project default.
29. an optional future compatibility mode can insert `$E0/$E1` wait states without changing address translation.
30. internal SDRAM video scheduling is not incorrectly used as the physical slot PH0 source unless the generated waveform is intentionally designed to meet the slot contract.
31. external reset enables the bootstrap-ROM overlay before reset-vector fetch.
32. external reset also enables the bootstrap-only ROM-load write gate.
33. bootstrap ROM reads occur at the normal 65C816 ROM logical addresses.
34. while the write gate is enabled, CPU stores to ROM 03 logical addresses update the underlying SDRAM ROM backing store and never modify bootstrap BRAM.
35. bootstrap raw-storage reads can obtain the ROM 03 image without ProDOS or the normal slot firmware stack.
36. the bootstrap overlay stays active until the complete ROM 03 SDRAM image is valid.
37. handoff closes the ROM-load write gate and disables the bootstrap overlay before ordinary ROM 03 execution continues.
38. after handoff, ROM-space reads never fall through to the small bootstrap ROM.
39. normal CPU writes cannot alter the SDRAM-backed ROM image.

---

## 19. Deferred Detail

The following detail is intentionally delegated rather than left architecturally unknown:

- exact per-address fast/slow table → `apple2gs-io-register-reference.md`;
- exact CYA register bits and reset state → I/O-register and memory references;
- complete memory/shadow mapping, ROM 03 SDRAM placement, bootstrap overlay decode, bootstrap ROM-load write gate, and post-boot ROM write protection → `apple2gs-memory-reference.md`;
- bootstrap raw-storage command/data path → project extension / hard-drive controller design documentation;
- exact Slotmaker decode and select waveforms → `apple2gs-expansion-slots-slotmaker-reference.md`;
- complete IRQ enable/pending/clear matrix → `apple2gs-interrupt-dma-reference.md`;
- detailed DMA edge cases → `apple2gs-interrupt-dma-reference.md`;
- IWM bit/media timing → `apple2gs-iwm-reference.md`.

These are documentation tasks against known hardware, not open architectural choices.

---

## 20. Primary Sources

The following sources are authoritative for this reference:

1. **Apple IIgs Hardware Reference**, Apple Computer.
2. **Apple IIgs Firmware Reference**, Apple Computer.
3. **Apple IIgs Technical Note #68 — Tips for I/O Expansion Slot Card Design**, especially:
   - PH2 versus PH0;
   - real fast/slow cycle times;
   - `/M2SEL`;
   - M2B0;
   - RDY;
   - IRQ/NMI/RESET setup;
   - DMA acquisition;
   - slot data-bus turnaround.
4. **Apple IIgs Technical Note #69 — The Ins and Outs of Slot Arbitration**.
5. ROM 03 technical/service documentation for CYA-specific behavior.
6. WDC 65C816 documentation for CPU-level bus/RDY behavior, used only where Apple motherboard documentation delegates processor details.

Where Apple Technical Note #68 uses FPI terminology, the behavior must be checked against ROM 03/CYA sources before translating an ASIC-internal statement directly into RTL. The external slot contract described by the note remains the required compatibility target unless ROM 03 documentation explicitly states otherwise.

---

## 21. Architectural Rules Locked by This Document

1. The FPGA has **no physical fast-RAM/slow-RAM implementation split**.
2. Ordinary `$E0/$E1` RAM is fast in the project.
3. Authentic `$E0/$E1` timing may be added later only as a compatibility feature.
4. `$C0xx` slow-I/O timing is authentic except documented fast-side exceptions.
5. Expansion slots use authentic PH0-based Apple II/IIgs timing.
6. The CPU does not need global 1-MHz mode for every I/O access.
7. Slow peripheral accesses are synchronized individually by motherboard logic.
8. Internal FPGA SDRAM/video arbitration is separate from physical slot PH0 timing.
9. RDY can extend an access without duplicating the transaction.
10. IRQ aggregation and NMI routing remain distinct.
11. DMA timing is documented hardware behavior, not an open design decision.
12. Peripheral timing cannot depend on MCU software response latency.
