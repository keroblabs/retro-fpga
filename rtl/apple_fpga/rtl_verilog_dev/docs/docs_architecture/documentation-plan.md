# Apple FPGA Architecture Documentation Plan

**Repository:** `keroblabs/apple_fpga`  
**Branch:** `architecture-review`  
**Path:** `docs/docs_architecture/documentation-plan.md`  
**Status:** Working plan for review  
**Purpose:** Define the documentation work required to establish a complete, authoritative hardware-architecture reference for the Apple IIgs reproduction implemented by this project, including deliberate project-specific peripherals.

---

## 1. Objective

The RTL in this repository is intended to reproduce the hardware behavior of an Apple IIgs while preserving Apple II / Apple IIe compatibility and adding project-specific peripherals.

The architecture documentation must therefore become the **hardware truth layer** for the project.

Its purpose is not to explain the current Verilog implementation. Instead, it must document the behavior of the real hardware accurately enough that:

1. RTL can be designed from it.
2. Existing RTL can be reviewed against it.
3. Testbenches can derive expected behavior from it.
4. Regressions can distinguish authentic Apple behavior from project-specific extensions.
5. Future hardware blocks can be added without repeatedly rediscovering the original machine architecture.
6. Model and motherboard-revision differences are explicit rather than accidentally merged.
7. Undefined, reserved, mirrored, multiplexed, timing-dependent, and side-effect behavior is recorded wherever software can observe it.

The target is a documentation set sufficient for a **complete Apple IIgs motherboard reproduction, including IWM and the motherboard devices around it**, with additional documents covering the external drive models and project-specific extensions needed for system-level verification.

---

## 2. Documentation Layers

The repository should maintain a strict separation between three kinds of documentation.

### 2.1 Architecture references — `docs/docs_architecture/`

These documents describe the **real machine**.

They should answer:

- What hardware existed?
- What address or signal selected it?
- What state did it contain?
- What happened on reads and writes?
- What timing constraints applied?
- What reset state did the hardware have?
- What behavior could software observe?
- What differences existed between IIgs motherboard revisions?
- Which behavior is inherited from Apple II / IIe compatibility hardware?

Architecture documents must avoid FPGA-specific implementation choices unless a short implementation note is needed to clarify an externally observable contract.

### 2.2 RTL design documents — `docs/docs_design/`

These documents describe **how this project implements the architecture**.

They may discuss:

- Verilog module boundaries
- arbitration implementation
- caches and BRAM
- FPGA clocking
- synthesis decisions
- internal interfaces
- test hooks
- deliberate implementation simplifications
- deviations that are invisible to software

Each design document should reference one or more architecture documents as its specification source.

### 2.3 Project extension architecture

The project contains hardware that is not part of a stock Apple IIgs.

Those additions must be documented separately so that Apple compatibility behavior and project extensions never become indistinguishable.

The proposed file is:

- `apple-fpga-extension-architecture.md`

It should cover only deliberate project additions such as host SPI facilities, communication channels, virtual-media bridges, SPI flash support, extended banking if retained, and other non-Apple peripherals.

---

## 3. Locked Project Boundaries

The following implementation boundaries are agreed for the project and should be treated as design constraints unless explicitly revisited.

### 3.1 CPU

The project will use an externally supplied **accurate 65C816 Verilog core**.

The architecture documentation does not attempt to specify or reproduce the internal CPU implementation. It assumes that the CPU core correctly implements the real processor.

The motherboard architecture must instead define the contract around the CPU:

- clocking and fast/slow cycle interaction
- bus timing
- wait-state / synchronization behavior
- reset
- interrupt inputs and vector interaction
- DMA bus removal / ownership
- address, data, and control interfaces visible to the motherboard

### 3.2 IIgs motherboard revision

The canonical target is the **ROM 03 Apple IIgs motherboard**.

ROM 00 / ROM 01 boards are out of scope as implementation targets. Earlier-board behavior should be mentioned only when needed to explain a source discrepancy or a ROM 03-specific difference.

The documentation should therefore avoid maintaining multiple hardware implementations in parallel.

### 3.3 FPGA / MCU boundary

The FPGA must reproduce the **authentic 65C816-visible hardware contract**.

A single external high-speed MCU may provide asynchronous peripheral and media services behind FPGA hardware blocks through an SPI bridge.

The governing rule is:

> The 65C816 must never depend on MCU firmware responding in real time to an ordinary motherboard register access.

Therefore:

- CPU-visible registers, latches, timers, interrupts, state machines, timing-critical behavior, and bus handshakes remain in FPGA logic.
- The MCU supplies events, sampled values, bulk data, media contents, and external-device services.
- FPGA-side FIFOs / buffers decouple motherboard timing from MCU and SD-card latency.

The final SPI service interface should evolve from the existing `onboard_io` SPI design into a more general **peripheral GLU / service bridge** with buffered endpoints rather than relying on byte-at-a-time polling for timing-critical hardware.

### 3.4 ADB

ADB device emulation may be implemented by the external MCU.

The FPGA must preserve the authentic ROM 03 CPU-facing ADB/GLU behavior:

- `$C024-$C027` register semantics
- buffering and status
- interrupt behavior
- reset behavior
- timing visible to IIgs firmware

The MCU may implement the external ADB device/protocol side, USB-to-ADB translation, or other input sources, provided the IIgs firmware cannot distinguish the implementation from the expected hardware contract.

### 3.5 Paddle / game-I/O timing

Paddle timing must reproduce the **real elapsed-time RC behavior**, independent of CPU execution speed.

The MCU supplies four reference values derived from ADC input, USB input, or another controller source.

On a paddle trigger at `$C070`:

- FPGA hardware starts the corresponding hardware-time measurement.
- `$C064-$C067` remain active until the authentic RC-equivalent timeout expires.
- The timeout uses a stable motherboard/system timebase, not a count of CPU cycles.
- Fast CPU operation therefore changes only how often software can poll the paddle input; it does not alter the physical paddle pulse width.

The final architecture review must also verify retrigger behavior against the real timer circuit rather than assuming every `$C070` access restarts an already-active timer.

### 3.6 Cassette

Cassette input/output is **not part of the ROM 03 motherboard target** and is removed from the authentic architecture scope.

Any future cassette-like functionality would be a project extension and must not occupy authentic IIgs semantics accidentally.

### 3.7 IWM and virtual floppy backend

The CPU-facing IWM is intended to become an **accurate hardware block**.

The preferred architecture is a hybrid:

```
65C816
  |
  v
accurate IWM RTL
  |
  v
timed media / track-buffer interface
  |
  +--> virtual track buffer <--> MCU <--> SD-card image
  |
  +--> possible future real 3.5-inch / 5.25-inch backend
```

The FPGA owns IWM-visible timing and state. The MCU does not feed individual disk bytes under CPU polling deadlines.

For virtual media:

- the MCU loads an entire track or substantial track segment into an FPGA buffer;
- the FPGA IWM consumes that buffered representation at authentic disk timing;
- writes are captured in FPGA buffering and returned asynchronously to the MCU;
- the backend representation should preserve enough low-level timing/bitstream information to support accurate IWM behavior.

Support for a physically real 3.5-inch or 5.25-inch drive remains an implementation option. The CPU-visible IWM architecture must not depend on which backend is used.

### 3.8 DMA and physical motherboard completeness

DMA belongs to the architecture of a **complete IIgs motherboard reproduction**.

The architecture documentation must therefore fully cover:

- slot DMA request/grant
- CPU suspension / bus ownership
- memory accessibility
- timing interaction
- relevant control/status behavior

Whether a first hardware revision physically exposes all slot/DMA signals is a board-design question, not an architecture-scope exception.

### 3.9 Video output

The project output standard is **VGA 640×480 @ 60 Hz with a 25.175 MHz pixel clock**.

Authentic Apple IIe / IIgs display behavior is documented in the architecture references.

The deliberate VGA conversion and scaling implementation is documented in:

- `docs/docs_design/apple2_video_design.md`

Architecture documents should therefore specify the source Apple display behavior, while the design document specifies how it is presented on VGA.

### 3.10 Audio output

The digital sound subsystem must preserve the authentic IIgs DOC / Sound-GLU behavior.

The analogue audio output stage is intended to **clone the op-amp circuitry used by the original IIgs hardware**, rather than use an unrelated FPGA audio architecture.

### 3.11 Hard-drive / mass-storage phases

Mass storage is divided into phases.

#### Phase 1 — Apple IIe-compatible ProDOS block device

The first hard-drive implementation should behave as a conventional Apple II / IIe expansion-slot block device compatible with **ProDOS 8 MLI**.

The device should use the normal Apple II slot architecture:

- slot I/O decode
- slot ROM firmware
- expansion ROM where required
- firmware-visible block-device entry points
- an FPGA-side hardware interface to the MCU/SD backend

At this phase, the internal storage implementation beyond the card interface is not visible to normal Apple software.

A project-only bootstrap backdoor is the exception: while the FPGA bootstrap ROM is active, it must be possible to read raw storage blocks containing the ROM 03 image without invoking the ProDOS MLI or depending on the normal slot-firmware stack. This raw path exists only to populate the SDRAM-backed ROM 03 image and is not part of the standard ProDOS block-device contract.

#### Future phase — SmartPort

SmartPort hard-drive support should be researched, documented, and planned as a later phase.

The architecture documentation must determine:

- SmartPort firmware signatures and entry points
- device enumeration
- block-device calls and status structures
- boot behavior
- relationship to ProDOS 8
- relationship to GS/OS
- whether the device should appear as an expansion-slot SmartPort card or through an internal/disk-port personality
- how this interacts with Slotmaker and ROM 03 internal-port assignments

No final SmartPort implementation choice is locked yet.

### 3.12 Memory-access timing policy

The FPGA implementation does **not** reproduce the physical IIgs distinction between fast RAM and slow RAM as different memory technologies or arbitration domains.

All ordinary RAM is implemented in FPGA-accessible memory with sufficient bandwidth for both CPU and video operation.

The project intentionally separates two concepts:

1. **Authentic ROM 03 architecture** — the real IIgs treated banks `$E0/$E1` as part of the slow side and synchronized those accesses through the Mega II timing domain.
2. **FPGA implementation policy** — ordinary RAM accesses in `$E0/$E1` are allowed to complete at the normal FPGA/CPU memory rate and are not artificially stretched to 1.024 MHz.

This is an intentional implementation deviation from the physical ROM 03 motherboard.

The reasons are:

- there is no physical Mega II DRAM arbitration requirement in the FPGA;
- video fetches are handled independently by the video/memory design;
- `docs/docs_design/apple2_video_design.md` defines the VGA-side video-fetch behavior;
- slowing ordinary `$E0/$E1` RAM accesses would reproduce a historical hardware constraint rather than satisfy an FPGA resource constraint.

However, the authentic architectural behavior must still be documented so that the deviation is explicit and reversible.

#### Authentic peripheral and slot timing

CPU-visible peripheral timing remains a compatibility requirement.

In particular:

- `$C0xx` motherboard I/O accesses must use authentic IIgs slow-I/O timing where required;
- physical/logical expansion-slot accesses must reproduce the real Apple II / IIgs slot timing contract;
- peripheral state machines whose behavior depends on elapsed time must remain tied to authentic hardware time rather than CPU instruction speed;
- device-specific compatibility timing, including IWM and paddle behavior, must not be relaxed merely because the FPGA memory is fast.

Software or firmware is **not** expected to switch the whole CPU to 1 MHz before each ordinary slow-I/O access. The motherboard-side bus logic must perform the required per-access synchronization / wait-state behavior.

#### `$E0/$E1` future wait-state option

The memory controller should be structured so that authentic wait states for ordinary `$E0/$E1` RAM accesses can be enabled later without redesigning the MMU.

If verification finds software that depends on the original slow-side memory-access latency — for example timing-sensitive raster code, demos, or other cycle-counted software — the project may add authentic `$E0/$E1` wait-state behavior as a compatibility option or make it mandatory.

Until such a requirement is demonstrated:

- `$E0/$E1` mapping, shadowing, aliasing, and video-buffer semantics must be authentic;
- ordinary `$E0/$E1` RAM access latency is intentionally accelerated;
- `$C0xx` and slot/peripheral timing remains authentic.

---

## 4. Source Authority and Review Rules

Architecture documents must not be based on a single secondary summary.

### 4.1 Preferred source order

Use, in descending priority where applicable:

1. Apple hardware reference manuals for the Apple IIgs and Apple IIe.
2. Apple technical notes, corrections, errata, engineering notes, and device documentation.
3. Original component documentation for devices used on the motherboard, for example the 65C816, IWM, SCC, and Ensoniq DOC.
4. Apple firmware listings and ROM behavior where hardware semantics are confirmed by firmware use.
5. Schematics and motherboard service documentation.
6. High-quality reverse-engineering references and established emulator implementations.
7. Existing project notes, archived RTL, and emulator code as corroborating evidence only.

When sources disagree, the architecture document must record the disagreement and state which interpretation is used and why.

### 4.2 OCR-derived material

OCR text is useful as an index, not as authority.

Any existing document derived from OCR must be checked for:

- transposed labels
- dropped negations
- incorrect bit numbering
- merged table rows
- missing overbars on active-low signals
- mistaken reserved fields
- mistaken read/write qualifications
- character recognition errors in addresses
- loss of timing qualifiers
- loss of motherboard-revision distinctions

The present `soft-switches-reformatted.md` is the clearest example and should be replaced as an authoritative source after its verified successor exists.

### 4.3 Hardware-visible behavior first

Every register or soft switch should document, where applicable:

- address
- symbolic name
- read behavior
- write behavior
- whether side effects occur on read, write, or any access
- reset state
- bit definitions
- writable mask
- readable mask
- undefined / floating / implementation-dependent bits
- mirrored addresses
- model/revision dependencies
- timing dependencies
- interrupt side effects
- interaction with other switches or devices

### 4.4 Preserve uncertainty explicitly

Do not fill gaps by inference unless the inference is clearly identified.

Use language such as:

- confirmed
- documented by Apple
- inferred from schematic
- observed in ROM behavior
- corroborated by emulator behavior
- unresolved
- motherboard-revision dependent

An unresolved detail is preferable to a confident but incorrect specification.

---

## 5. Current Architecture Documents

The current directory contains five architecture references.

### 5.1 `apple2-memory-reference.md`

**Disposition:** Keep and review.

This document is valuable as the Apple IIe / Mega II compatibility memory reference. Its natural scope is the 128 KiB main/auxiliary compatibility architecture:

- RAMRD / RAMWRT
- ALTZP
- 80STORE
- PAGE2 interaction
- INTCXROM / INTC3ROM
- Language Card behavior
- Apple IIe-compatible Cx ROM routing

It should **not** be expanded until it becomes the entire IIgs memory-system document.

A separate IIgs memory document will cover the 24-bit address space, slow/fast RAM, ROM banks, shadowing, FPI/CYA behavior, and memory expansion.

### 5.2 `apple2-standard-video-reference.md`

**Disposition:** Keep and perform a full correctness review.

Scope should remain the inherited Apple II video modes:

- 40-column text
- 80-column text
- lo-res
- hi-res
- double hi-res
- mixed mode
- legacy display memory layout
- artifact / digital color behavior
- character-selection interactions relevant to video

The review must pay particular attention to DHIRES / AN3 / IOU control semantics and any behavior that differs between Apple IIe interpretation and IIgs compatibility logic.

### 5.3 `apple2gs-super-hires-reference.md`

**Disposition:** Keep and review.

Scope should remain the Super Hi-Res memory and pixel-format architecture:

- 320 / 640 mode
- linear framebuffer
- scan-line control bytes
- palettes
- fill mode
- per-line mode selection

It should not be overloaded with the full VGC register, timing, border, counter, and interrupt architecture. Those belong in a dedicated VGC reference.

### 5.4 `apple2-disk-ii-reference.md`

**Disposition:** Keep and review.

This should remain the reference for the original 5.25-inch Disk II controller model and media behavior needed for Apple II compatibility.

It must not be used as the architectural specification for the Apple IIgs motherboard disk controller.

A dedicated IWM reference is required.

### 5.5 `soft-switches-reformatted.md`

**Disposition:** Superseded; retained only as an OCR/source-cleanup artifact.

This document is useful as an address index but is explicitly OCR-derived and already contains verification-impacting uncertainty and errors.

Known review areas include:

- annunciator clear/set naming in the `$C058-$C05F` range
- paddle inputs `$C064-$C067`
- DHIRES / AN3 multiplexed semantics
- IIgs-specific I/O registers with incomplete bit descriptions
- `$C071-$C07F` behavior
- CYA/FPI and motherboard-revision-dependent registers
- interrupt-control registers
- disk, sound, ADB, RTC, SCC, ROM-bank, shadow, and speed registers

`apple2gs-io-register-reference.md` is now the canonical ROM 03 `$C000-$C0FF` source of truth. `soft-switches-reformatted.md` must not be used as an implementation or verification specification and is retained only for provenance / OCR cleanup comparison.

---

## 6. Target Architecture Document Set

The following document set is the target for complete system coverage.

The order below is not merely organizational: it reflects dependency relationships and recommended review priority.

---

## 6.1 System-level references

### 6.1.1 `apple2gs-system-architecture-reference.md`

**Priority:** Critical  
**Role:** Top-level map of the machine.

Cover:

- externally supplied accurate 65C816 CPU core and motherboard-side contract
- Mega II compatibility subsystem
- FPI and CYA roles
- authentic ROM 03 memory regions and their original timing classes
- FPGA memory implementation policy, including accelerated ordinary `$E0/$E1` RAM access
- ROM
- VGC
- Slotmaker / expansion-bus logic
- IWM
- SCC
- ADB subsystem
- Sound GLU / Ensoniq DOC
- RTC
- game I/O
- interrupt routing
- DMA routing
- system clock domains
- major buses
- ownership of address ranges
- motherboard block diagram
- relationship between Apple II compatibility hardware and IIgs-native hardware

This document should be the first reference read when determining which subsystem owns a behavior.

### 6.1.2 `apple2gs-core-bus-and-timing-reference.md`

**Priority:** Critical  
**Role:** Define the CPU-to-system electrical/logical timing contract.

Cover:

- 65C816 bus phases relevant to motherboard logic
- system clocks
- fast CPU operation
- 1 MHz compatibility cycles
- synchronization between CPU timing and authentic slow-I/O / slot timing
- cycle stretching and wait-state insertion
- authentic `$C0xx` I/O timing
- authentic slot-cycle timing
- documented real-hardware `$E0/$E1` slow-side behavior
- intentional FPGA acceleration of ordinary `$E0/$E1` RAM accesses
- optional future `$E0/$E1` wait-state support if software compatibility requires it
- ROM timing
- Mega II access timing
- slot-cycle timing
- RDY / wait-state behavior where applicable
- reset sequencing
- bus ownership transitions
- implications for DMA
- timing visible to software

This becomes the timing reference for RTL verification. It specifies motherboard interaction with the processor, not the internal implementation of the 65C816 core.

---

## 6.2 Memory and address decoding

### 6.2.1 `apple2gs-memory-reference.md`

**Priority:** Critical  
**Role:** Native IIgs memory architecture.

Cover:

- complete 24-bit CPU memory map
- banks `$00/$01`
- banks `$E0/$E1`, including their authentic ROM 03 role and original slow-side timing
- FPGA policy of keeping ordinary `$E0/$E1` RAM accesses fast
- optional future wait-state compatibility mode
- other RAM / expansion RAM regions
- expansion RAM
- ROM banks
- complete ROM 03 image mapped into SDRAM
- external-reset-enabled bootstrap-ROM overlay banked into the normal CPU ROM address space
- bootstrap-only ROM-load write gate: stores to ROM 03 logical addresses populate the underlying SDRAM ROM backing store
- reset-vector/bootstrap handoff from FPGA boot ROM to SDRAM-backed ROM 03
- CPU-visible read-only protection of the SDRAM-backed ROM region after handoff
- bootstrap raw-storage path used to obtain the ROM 03 image before ProDOS/normal slot firmware is available
- I/O mirroring
- Apple IIe compatibility mapping
- Language Card mapping
- shadowing
- SHADOW register
- STATE register
- ROMBANK
- speed / CYA controls that affect memory behavior
- bank wrapping and aliasing where hardware-visible
- SHR framebuffer mapping
- write shadow / read-source behavior
- accesses that require authentic slow peripheral/slot timing
- the distinction between real-hardware slow-side memory timing and the project's accelerated `$E0/$E1` implementation
- ROM 03 CYA behavior, with earlier FPI behavior mentioned only where needed to prevent source confusion

This document should reference, rather than duplicate, the detailed IIe bank-switch rules in `apple2-memory-reference.md`.

### 6.2.2 `apple2gs-io-register-reference.md`

**Priority:** Critical / first detailed rewrite  
**Role:** Canonical motherboard `$C000-$C0FF` register reference.

For every address, define:

- name
- subsystem owner
- access type
- read result
- write result
- side effects
- reset state
- bit definitions
- reserved bits
- mirror behavior
- interrupt relationships
- revision dependence
- compatibility-mode interpretation
- interactions with other registers

Particular care is required for addresses whose meaning changes according to mode or control state.

This document should become the source used to verify address decoders and register blocks.

---

## 6.3 Interrupts, DMA, and expansion bus

### 6.3.1 `apple2gs-interrupt-dma-reference.md`

**Priority:** Critical

Cover:

- IRQ sources
- NMI sources
- ABORT where applicable
- VBL interrupt
- quarter-second interrupt
- one-second interrupt
- scan-line interrupt
- Mega II mouse interrupts
- ADB interrupt behavior
- SCC interrupts
- DOC interrupts
- slot interrupts
- IWM-related interrupt behavior if any
- interrupt enable registers
- pending/status registers
- clear/acknowledge mechanisms
- priority and aggregation
- vector behavior relevant to hardware
- DMA request/grant behavior
- DMA arbitration
- CPU suspension during DMA
- slot DMA
- DMA control/status register behavior
- interactions with authentic memory regions and CPU/slot timing classes

### 6.3.2 `apple2gs-expansion-slots-slotmaker-reference.md`

**Priority:** High

Cover:

- seven Apple II expansion slots
- slot I/O ranges
- `$Cn00` ROM space
- `$C800-$CFFF` expansion ROM ownership
- `$CFFF` release behavior
- Slotmaker behavior
- SLTROMSEL
- internal versus external device selection
- DEVSEL
- IOSEL
- ROMSEL
- /INH
- IRQ
- NMI
- DMA
- slot timing
- slot 3 special handling
- built-in device substitution for slots
- compatibility implications

---

## 6.4 Video subsystem

### 6.4.1 Existing `apple2-standard-video-reference.md`

Retain as the legacy display-format reference.

### 6.4.2 Existing `apple2gs-super-hires-reference.md`

Retain as the SHR memory/pixel-format reference.

### 6.4.3 `apple2gs-vgc-reference.md`

**Priority:** High  
**Role:** Hardware behavior of the IIgs video controller.

Cover:

- VGC role
- legacy versus SHR selection
- border generation and border color
- text/background color
- monochrome controls
- horizontal timing
- vertical timing
- counters exposed to software
- blanking intervals
- SHR scan-line control consumption
- palette timing
- scan-line interrupt timing
- VGCINT behavior
- New Video register interactions
- relationship to Mega II legacy-video generation
- composite/RGB source behavior where architecturally relevant
- motherboard revision dependencies

### 6.4.4 `apple2gs-character-generator-reference.md`

**Priority:** Medium

Cover:

- character ROM organization
- primary character set
- alternate character set
- MouseText
- inverse / flashing behavior
- international/language character selection
- LANGSEL
- CHARROM
- Mega II character-generator behavior
- revision differences if present

---

## 6.5 Disk subsystem

### 6.5.1 Existing `apple2-disk-ii-reference.md`

Retain as the 5.25-inch Disk II compatibility/media reference.

### 6.5.2 `apple2gs-iwm-reference.md`

**Priority:** Critical  
**Role:** Motherboard floppy-controller specification.

Cover:

- IWM architecture
- relationship to original Woz Disk II state machine
- Q6/Q7 behavior
- IWM mode register
- data register
- status register
- handshake register
- asynchronous mode
- synchronous mode
- timing modes / speed control
- shift-register behavior
- write underrun / read-ready semantics
- write-protect sensing
- drive selection
- motor control
- 5.25-inch operation
- 3.5-inch operation
- IIgs motherboard wiring
- `$C031` disk register interaction
- reset behavior
- access timing
- software-visible edge cases

The IWM document must be independently authoritative and may reference the Disk II document for media/controller compatibility details.

The planned implementation boundary is an accurate CPU-facing/timing-faithful IWM in FPGA with a buffered media backend. The MCU should preload track data into FPGA buffering rather than service individual disk-byte deadlines. The IWM architecture must remain compatible with a future physical-drive backend.

### 6.5.3 `apple35-drive-reference.md`

**Priority:** High

Cover:

- 3.5-inch Apple drive signaling
- drive selection
- motor / enable semantics
- head selection
- variable-speed zones
- track geometry
- sector organization
- GCR encoding used by the relevant drives
- tachometer / status behavior where applicable
- media timing
- write-protect
- eject behavior if hardware-visible
- how the IWM communicates with the drive

This provides the drive-side behavioral model needed for IWM verification.

---

## 6.6 Input devices and ADB

### 6.6.1 `apple2gs-adb-reference.md`

**Priority:** High

Cover:

- ADB electrical/logical protocol relevant to the IIgs
- ADB controller / GLU
- keyboard
- mouse
- device addressing
- talk/listen/flush/reset commands
- SRQ
- autopoll behavior
- keyboard data
- modifiers
- mouse deltas/buttons
- `$C024-$C027`
- status and interrupt behavior
- reset behavior
- motherboard-revision differences

The architecture document should distinguish the external ADB protocol from the IIgs CPU-visible register interface.

### 6.6.2 `apple2gs-game-io-reference.md`

**Priority:** Medium

Cover:

- pushbuttons
- all four paddle inputs
- paddle timing
- paddle trigger
- annunciators
- speaker strobe
- authentic RC-equivalent paddle pulse timing independent of CPU speed
- MCU-loaded paddle reference values
- trigger/retrigger behavior of the real timer circuit
- game connector behavior
- soft-switch addresses
- read polarity
- timing visible to polling loops

This document should resolve all `$C058-$C070` ROM 03 compatibility behavior. Cassette I/O is explicitly out of scope.

---

## 6.7 Serial communications

### 6.7.1 `apple2gs-scc-serial-reference.md`

**Priority:** High

Cover:

- SCC device identity and IIgs wiring
- channels A and B
- control/data ports
- register-selection protocol
- clocks
- baud-rate generation
- interrupt outputs
- modem/printer-port mapping
- handshaking
- AppleTalk-relevant behavior
- reset defaults
- CPU-visible timing requirements

Do not reproduce the entire SCC data sheet unnecessarily; document the subset required to model the device correctly in the IIgs.

---

## 6.8 Sound subsystem

### 6.8.1 `apple2gs-sound-doc-reference.md`

**Priority:** High

Cover:

- Ensoniq 5503 DOC role
- Sound GLU
- sound RAM
- DOC register map
- oscillator control
- waveform addressing
- frequency
- volume
- channel/oscillator modes
- interrupts
- sound-RAM CPU access
- DOC versus CPU arbitration
- SOUNDCTL
- SOUNDDATA
- SOUNDADRL/H
- analog/master-volume controls visible to software
- reset behavior

---

## 6.9 RTC and parameter RAM

### 6.9.1 `apple2gs-rtc-reference.md`

**Priority:** Medium

Cover:

- clock/calendar device
- battery-backed RAM / parameter RAM
- CLOCKDATA
- CLOCKCTL
- serial transaction mechanism
- read/write direction
- chip-enable / transfer sequencing
- busy semantics
- address/data protocol
- reset and power-off retention
- fields relied upon by firmware

---

## 6.10 Project-specific extensions

### 6.10.1 `apple-fpga-extension-architecture.md`

**Priority:** High once Apple register-map work begins.

Cover all deliberate non-Apple functionality, including as applicable:

- peripheral GLU / MCU service bridge
- host SPI transport
- host communication channels
- buffered virtual floppy media backend
- Phase-1 ProDOS 8 MLI hard-drive interface
- bootstrap-only raw hard-drive/storage read backdoor for ROM 03 loading
- future SmartPort mass-storage architecture
- SPI flash master
- custom register windows
- diagnostic/test interfaces
- extended memory-banking features
- FPGA-specific boot facilities
- additional telemetry
- any hardware not present on an original IIgs

Each extension must state:

- address allocation
- why it does not conflict with authentic hardware
- reset state
- register behavior
- host-side contract
- whether Apple software can see it
- whether it is enabled by default
- compatibility risks

---

## 7. Review and Creation Order

The recommended sequence is designed to establish common truth before reviewing dependent subsystems.

### Phase 1 — Foundation

1. ✅ Create/review `documentation-plan.md`.
2. ✅ Create `apple2gs-system-architecture-reference.md`.
3. ✅ Create `apple2gs-core-bus-and-timing-reference.md`.
4. ✅ Create `apple2gs-io-register-reference.md`.
5. Create `apple2gs-memory-reference.md`.

**Reason:** Nearly every later subsystem depends on register ownership, bus timing, memory mapping, and the ROM 03 target boundary.

### Phase 2 — Correct current implemented functionality

6. Review `apple2-memory-reference.md`.
7. Review `apple2-standard-video-reference.md`.
8. Review `apple2gs-super-hires-reference.md`.
9. Create `apple2gs-vgc-reference.md`.
10. Review `apple2-disk-ii-reference.md`.
11. Create `apple2gs-interrupt-dma-reference.md`.

**Reason:** These documents directly affect RTL already present in the repository.

### Phase 3 — Native IIgs motherboard peripherals

12. Create `apple2gs-iwm-reference.md`, including the buffered-track backend boundary.
13. Create `apple35-drive-reference.md`.
14. Create `apple2gs-adb-reference.md`, with the authentic FPGA register/GLU side separated from MCU device emulation.
15. Create `apple2gs-scc-serial-reference.md`.
16. Create `apple2gs-sound-doc-reference.md`.
17. Create `apple2gs-rtc-reference.md`.
18. Create `apple2gs-game-io-reference.md`, including RC-equivalent paddle timing.
19. Create `apple2gs-character-generator-reference.md`.

### Phase 4 — Expansion, DMA, and mass storage

20. Create `apple2gs-expansion-slots-slotmaker-reference.md`.
21. Complete DMA/slot cross-checks as part of the full-motherboard target.
22. Document the Phase-1 Apple IIe-compatible ProDOS 8 MLI block-device architecture.
23. Research and document SmartPort as a future hard-drive phase.
24. Define the FPGA peripheral-GLU / MCU SPI service bridge.
25. Create `apple-fpga-extension-architecture.md`.

### Phase 5 — Integration audit

26. Cross-check every `$C000-$C0FF` address against subsystem documents.
27. Cross-check every 24-bit memory-map region.
28. Cross-check every IRQ/NMI/DMA source.
29. Cross-check reset state across all devices.
30. Confirm all implemented behavior is ROM 03 appropriate.
31. Cross-check current RTL against the architecture references.
32. Convert discrepancies into RTL-review tasks or documented intentional extensions.

---

## 8. Per-Document Completion Standard

An architecture document is not considered complete merely because it contains descriptive prose.

Where applicable, each document should contain the following.

### 8.1 Scope

- hardware covered
- hardware explicitly not covered
- target machine/revision
- companion references

### 8.2 Hardware overview

- purpose
- relationship to surrounding devices
- block diagram where useful
- important clock domains

### 8.3 CPU-visible interface

- complete address map
- registers
- soft switches
- ROM windows
- read/write semantics
- mirrors and aliases

### 8.4 Bit-level register definitions

For each bit:

- name
- read value
- write behavior
- reset value
- reserved/undefined behavior
- side effects

### 8.5 State machines

Document hardware sequencing where software can observe it.

Examples:

- Language Card pre-write
- IWM read/write sequencing
- ADB transactions
- RTC transactions
- interrupt latching
- SCC register selection
- DOC access
- slot ROM selection

### 8.6 Timing

Record timing wherever correctness depends on it:

- clock frequency
- cycle phase
- minimum/maximum delays
- polling windows
- handshakes
- synchronization
- wait states
- interrupt assertion timing
- DMA timing

### 8.7 Reset / power-on behavior

State:

- register reset values
- latched state
- selected devices
- enabled/disabled modes
- memory visibility
- interrupt defaults

### 8.8 Revision differences

Any behavior that is not universal across IIgs systems must be identified.

### 8.9 Verification notes

Each document should end with a hardware-verification checklist that can later be converted into tests.

Examples:

- reset checks
- address decode checks
- state transition checks
- readback checks
- timing checks
- interrupt checks
- mirrored-address checks

### 8.10 Sources

List primary and corroborating sources.

If a behavior is based on interpretation rather than explicit primary-source text, identify that fact.

---

## 9. Cross-Document Consistency Requirements

The documentation set must behave as one architecture, not as isolated essays.

### 9.1 Register ownership

Every authentic motherboard address should have one canonical owner.

The I/O-register document may summarize a register, but detailed semantics should live in the owning subsystem document.

### 9.2 Shared registers

Registers that affect multiple subsystems require explicit cross-links.

Examples include:

- NEWVIDEO
- SHADOW
- SPEED/CYAREG
- STATE
- ROMBANK
- VGCINT
- INTEN
- INTFLAG
- SCANINT
- DISKREG

### 9.3 Naming

Use stable signal/register terminology.

Where Apple documentation uses multiple names, list aliases but select one canonical project name.

### 9.4 Active polarity

Always state active-high / active-low explicitly for hardware signals.

Do not depend only on a slash, overbar, or historical typography.

### 9.5 Address notation

Use:

- `$C029` for 16-bit compatibility-space addresses
- `$E1/2000` or `$E12000` only with an explicit convention
- 24-bit full addresses where ambiguity exists

The chosen 24-bit notation should be standardized in the system-architecture document.

---

## 10. Relationship to RTL Verification

Architecture documents should drive verification directly.

For each RTL subsystem we should eventually maintain a mapping:

| RTL area | Primary architecture references |
|---|---|
| `apple2_memory`, `rtl/mmu/*` | IIe memory reference, IIgs memory reference, bus/timing, I/O register reference |
| `softswitch.v` | I/O register reference, IIe memory, standard video, game I/O, interrupt reference |
| `apple2_video.v`, `rtl/apple2_video/*` | standard video, SHR, VGC, character generator |
| `onboard_io.v` | game I/O, project extension architecture, transitional MCU SPI bridge |
| future peripheral GLU / MCU bridge | ADB, virtual-media backend contracts, extension architecture |
| future IWM RTL | IWM, Disk II, 3.5-inch drive, buffered-track backend contract |
| future ProDOS block-device RTL | expansion-slot architecture, ProDOS 8 block-device architecture, extension architecture |
| future SCC RTL | SCC serial reference |
| future DOC RTL | sound/DOC reference |
| future RTC RTL | RTC reference |
| future slot RTL | expansion/Slotmaker, interrupt/DMA |
| future ADB RTL | ADB reference |
| `spi_flash_master/*` | extension architecture |

Test plans should cite architecture sections rather than relying only on design-document prose.

---

## 11. Immediate Known Review Items

The following items should be treated as early verification targets because the current references are known to be incomplete or potentially misleading.

1. Rebuild the `$C000-$C0FF` map from authoritative sources.
2. Correct all four paddle addresses `$C064-$C067`.
3. Correct annunciator clear/set semantics in `$C058-$C05F`.
4. Document DHIRES versus AN3 behavior accurately, including control-state multiplexing.
5. Resolve the exact IIgs semantics of `$C071-$C07F`.
6. Resolve ROMBANK.
7. Resolve NEWVIDEO bits completely.
8. Resolve LANGSEL and CHARROM.
9. Resolve DISKREG and its IWM interaction.
10. Resolve SHADOW and STATE behavior.
11. Resolve CYAREG/SPEED behavior per motherboard revision.
12. Resolve DMAREG.
13. Resolve VGCINT / SCANINT / INTEN / INTFLAG and acknowledgement rules.
14. Resolve ADB keyboard/mouse registers and status/interrupt behavior.
15. Resolve RTC register protocol.
16. Resolve SCC CPU interface.
17. Resolve DOC / sound GLU register semantics.
18. Review Language Card access-sequence wording against real hardware.
19. Review slot C8 ROM ownership and `$CFFF` side effects.
20. Review reset defaults independently for IIe compatibility state and IIgs-native state.
21. Replace the existing CPU-cycle-based paddle counter model with verified RC-equivalent elapsed-time behavior.
22. Remove cassette semantics from the ROM 03 architecture path and identify any current RTL/design references that must be retired.
23. Define the final peripheral GLU / MCU SPI service boundary and buffering requirements.
24. Define the accurate-IWM / buffered-track interface used by the MCU virtual-drive backend.
25. Document a Phase-1 Apple IIe-compatible ProDOS 8 MLI block-device card.
26. Research and document SmartPort for a later mass-storage phase.
27. Document the authentic ROM 03 `$E0/$E1` slow-side timing, while preserving the project decision to keep ordinary FPGA `$E0/$E1` RAM accesses fast.
28. Verify all `$C0xx` and expansion-slot accesses that require authentic 1.024-MHz-side synchronization and define their wait-state behavior.
29. Keep the MMU/memory-controller structure able to add `$E0/$E1` wait states later if timing-sensitive software requires them.
30. Define the ROM 03 SDRAM mapping and banked bootstrap path: external reset overlays the bootstrap ROM at normal CPU ROM addresses and enables the ROM-load write gate.
31. Define the ROM-load write gate so bootstrap-time stores to ROM 03 logical addresses populate the underlying SDRAM ROM backing store while the bootstrap BRAM remains read-only.
32. Define the hard-drive/storage bootstrap raw-read backdoor used to obtain the ROM 03 image before ProDOS/normal slot firmware is available.
33. Verify controlled handoff: once the complete SDRAM ROM image is valid, close the write gate, disable the bootstrap overlay, serve normal ROM reads from SDRAM, and block normal ROM writes.

---

## 12. Deliberate Non-Goals

The architecture set does not need to reproduce every fact known about every chip.

It should avoid unnecessary detail that is invisible to software or irrelevant to RTL behavior.

Examples:

- internal implementation of the externally supplied 65C816 core
- ROM 00 / ROM 01 motherboard reproduction
- transistor-level implementation of Apple ASICs
- analog monitor circuitry beyond the digital contract required by the FPGA
- full internal transistor implementation of the SCC or DOC
- mechanical drive details that cannot affect controller-visible timing
- firmware algorithms unless they demonstrate or depend on hardware behavior
- FPGA implementation strategies

The rule is:

> Document enough of the real hardware to reproduce every externally observable behavior that matters to compatible software and peripherals.

---

## 13. Proposed End State

When this plan is complete, `docs/docs_architecture/` should provide a coherent specification of:

- the complete IIgs motherboard
- Apple II / IIe compatibility behavior
- native IIgs 24-bit memory
- authentic peripheral/slot timing and the documented `$E0/$E1` timing deviation
- video and VGC
- interrupts
- DMA
- expansion slots
- IWM
- 5.25-inch and 3.5-inch disk behavior
- ADB keyboard/mouse
- SCC serial interfaces
- Ensoniq DOC sound
- RTC/parameter RAM
- game I/O
- character generation
- ROM 03 motherboard behavior and only the earlier-revision differences needed to interpret sources
- FPGA/MCU peripheral service boundary
- buffered virtual-floppy backend
- Phase-1 ProDOS 8 MLI hard drive
- documented future SmartPort path
- project-specific peripherals

At that point, the architecture documents become the baseline against which all existing and future Verilog should be verified.

---

## 14. Working Rule for Future Architecture Changes

Before adding or changing RTL that models authentic Apple IIgs hardware:

1. Identify the owning architecture document.
2. Confirm that the required hardware behavior is documented.
3. If it is not documented, update the architecture reference first.
4. Review the design document against the architecture.
5. Implement or modify RTL.
6. Add verification derived from the architecture reference.
7. Document any intentional deviation as a project extension.

This keeps the repository moving from **hardware truth → design → RTL → verification**, rather than allowing implementation assumptions to become architecture by accident.
