# Apple IIgs ROM 03 System Architecture Reference

**Project:** Apple FPGA  
**Architecture target:** Apple IIgs ROM 03 motherboard  
**Document role:** Top-level hardware architecture reference  
**Status:** Phase 1 foundation reference  
**Implementation branch:** `architecture-review`

---

## 1. Purpose

This document defines the **top-level system architecture** that the Apple FPGA project is intended to reproduce.

It is deliberately broader than any individual RTL block. Its job is to answer:

- what major hardware functions exist in a ROM 03 Apple IIgs;
- which subsystem owns each function;
- how the 65C816 reaches memory, I/O, slots, video, sound, disk, serial, ADB, and other motherboard resources;
- which timing domains matter at the architectural boundary;
- which behaviors are inherited from the Apple II / IIe compatibility architecture;
- which functions are implemented directly in FPGA logic;
- which external services may be delegated to the project MCU;
- which deliberate FPGA implementation differences are allowed without redefining the real ROM 03 architecture.

This document is **not** the detailed specification for every register, timing edge, or state machine. Those details belong in the subsystem references listed in §15.

The architecture hierarchy is:

```
real ROM 03 hardware behavior
        |
        v
docs/docs_architecture/*
        |
        v
docs/docs_design/*
        |
        v
RTL + verification
```

The architecture references define the machine being reproduced. The design documents define how the FPGA project implements that machine.

---

## 2. Scope

### 2.1 In scope

The target system includes the complete ROM 03 motherboard architecture relevant to software and expansion-hardware compatibility:

- externally supplied accurate 65C816 CPU core;
- ROM 03 CYA-based processor/memory interface;
- Mega II Apple II / IIe compatibility functions;
- ROM 03 memory map;
- Apple IIe-compatible main/auxiliary banking;
- Language Card behavior;
- shadowing and IIgs memory controls;
- standard Apple II video;
- IIgs Super Hi-Res video and VGC-visible behavior;
- motherboard I/O page;
- interrupt aggregation;
- DMA architecture;
- seven Apple II expansion slots and internal-port selection;
- Slotmaker / slot-control behavior;
- IWM floppy controller;
- 5.25-inch and 3.5-inch disk behavior;
- ADB CPU-visible interface;
- SCC serial ports;
- Ensoniq DOC sound subsystem;
- sound RAM;
- RTC / battery-backed parameter storage;
- game I/O;
- speaker behavior;
- ROM 03 firmware-visible motherboard resources.

### 2.2 Out of scope

The following are not system-architecture targets:

- ROM 00 or ROM 01 motherboard reproduction;
- internal implementation of the 65C816 core;
- transistor-level reproduction of Apple ASICs;
- cassette input/output as authentic ROM 03 hardware;
- analogue composite/RGB display electronics where they do not affect software-visible behavior;
- physical DRAM contention where the FPGA can reproduce the same software-visible result without it;
- exact analogue internals of unrelated external peripherals.

Earlier IIgs hardware may be discussed only where necessary to prevent an older source from being applied incorrectly to ROM 03.

---

## 3. Canonical ROM 03 System Model

The ROM 03 motherboard is treated as a system built around four architectural regions:

1. **65C816 / CYA processor and memory side**
2. **Mega II Apple II compatibility side**
3. **IIgs-native motherboard peripherals**
4. **Apple II expansion-slot / internal-port environment**

At a high level:

```
                                 +----------------------+
                                 |   65C816 CPU core    |
                                 |   accurate external  |
                                 |   Verilog block      |
                                 +----------+-----------+
                                            |
                                  CPU address/data/control
                                            |
                                 +----------v-----------+
                                 |        CYA           |
                                 | processor / memory   |
                                 | timing / mapping     |
                                 +----+-------------+---+
                                      |             |
                           memory / ROM|             | Mega II-side access
                                      |             |
             +------------------------+             +----------------------+
             |                                                       |
     +-------v--------+                                      +-------v-------+
     | FPGA system   |                                      |    Mega II    |
     | memory / ROM  |                                      | Apple II core |
     +-------+--------+                                      +---+---+---+---+
             |                                                   |   |   |
             |                                                   |   |   +--> game I/O /
             |                                                   |   |        compatibility I/O
             |                                                   |   |
             |                                                   |   +------> legacy video
             |                                                   |
             |                                                   +----------> slot / I/O decode
             |
             +-----------------------+
                                     |
                           IIgs-native resources
                                     |
          +-------------+------------+-------------+-------------+
          |             |            |             |             |
        VGC/IIGS       IWM          SCC        ADB/GLU        DOC/Sound
        video          disk         serial     keyboard/      subsystem
                                                mouse
          |
          +--> authentic Apple display semantics
               --> project VGA renderer/output
```

This is an architectural diagram, not an RTL module diagram.

The actual project may combine or partition these functions differently provided the software-visible hardware contract remains correct.

---

## 4. ROM 03 versus Earlier IIgs Boards

The project target is **ROM 03 only**.

The ROM 03-generation motherboard replaces the original FPI-centered fast-side organization with the **CYA (Control Your Apple)** ASIC and expands both onboard fast-side memory and ROM.

For project purposes the important ROM 03 facts are:

- CYA is the canonical processor/memory-control ASIC model.
- Mega II remains the Apple II compatibility core.
- the board contains 128 KiB associated with the Mega II compatibility side;
- the ROM 03-generation board provides 1 MiB of fast-side system RAM;
- ROM space is expanded to 256 KiB;
- the keyboard/ADB controller implementation differs from earlier systems;
- ROM 03 firmware contains later tools and revised built-in device handling;
- ROM 03 has improved internal/external slot coexistence support at the firmware/system-software level.

The system architecture must not accidentally import FPI-only behavior into CYA logic.

Section 4 of this document is the canonical revision guardrail. Earlier-board differences should be documented locally in subsystem references only when they are needed to interpret an older source correctly.

---

## 5. 65C816 CPU Boundary

### 5.1 CPU implementation

The CPU will be supplied later as an **accurate 65C816 Verilog core**.

The Apple FPGA project does not attempt to define how that core internally implements:

- instruction decoding;
- native versus emulation mode;
- register file behavior;
- decimal arithmetic;
- exception sequencing;
- interrupt-vector generation;
- instruction-cycle microarchitecture.

Those are CPU-core responsibilities.

### 5.2 Motherboard responsibilities

The motherboard side must reproduce the real IIgs contract presented to the CPU:

- 24-bit address space;
- 8-bit data bus behavior;
- read/write qualification;
- bus-cycle completion;
- slow-I/O synchronization;
- expansion-slot timing;
- reset;
- IRQ;
- NMI;
- ABORT where architecturally required;
- vector-pull-sensitive motherboard behavior where applicable;
- DMA ownership transfer;
- memory and ROM mapping;
- I/O decode.

The future `apple2gs-core-bus-and-timing-reference.md` will define this interface in detail.

---

## 6. CYA and the Processor / Memory Side

### 6.1 Architectural role

On ROM 03, CYA is the fast-side processor and memory-control ASIC.

At the architectural level it is responsible for functions including:

- CPU timing control and fast/slow-side synchronization;
- access to fast-side RAM;
- access to ROM;
- interface between the CPU side and Mega II side;
- memory shadowing controls;
- speed control;
- DMA-related bank/control behavior;
- other ROM 03 memory-control functions documented through the IIgs I/O registers.

The FPGA is not required to reproduce CYA internally as one monolithic RTL block.

CYA-visible register reset values should follow documented ROM 03 hardware behavior wherever Apple documents them or firmware depends on them. For registers/bits whose reset state is genuinely undocumented and not compatibility-critical, the project default is zero rather than inventing undocumented power-on state.

Instead, the CYA-visible contract may be divided between:

- CPU clock / wait-state control;
- MMU/address translation;
- soft-switch/control registers;
- memory arbitration;
- shadowing logic;
- slot/peripheral timing logic.

### 6.2 Project memory implementation policy

The real IIgs distinguishes a fast side and a 1.024-MHz Mega II side.

The Apple FPGA architecture records that real behavior, but the FPGA does **not** reproduce physically separate fast and slow RAM technologies.

The project decision is:

- ordinary FPGA RAM accesses may run at the normal FPGA/CPU memory rate;
- ordinary RAM in banks `$E0/$E1` is **not artificially slowed** to 1.024 MHz;
- `$E0/$E1` mapping, shadowing, aliasing, video-buffer meaning, and all other software-visible semantics remain authentic;
- the MMU/bus controller should retain a clean path for future `$E0/$E1` wait states if timing-sensitive software demonstrates a compatibility requirement.

This is an intentional implementation deviation from physical ROM 03 timing.

### 6.3 Timing that remains mandatory

The memory acceleration decision does **not** relax peripheral timing.

Authentic timing remains required for:

- `$C0xx` motherboard I/O accesses where the IIgs uses slow-side synchronization;
- expansion-slot accesses;
- onboard peripheral and slot I/O synchronization to the 1.024-MHz side;
- slot ROM/device cycles where external slot timing applies;
- IWM timing;
- paddle elapsed-time behavior;
- SCC/DOC/ADB/RTC behavior where timing is software-visible;
- interrupt timing where software can observe the ordering;
- DMA bus behavior.

Software is not expected to put the entire machine into 1-MHz mode before every ordinary I/O access. The motherboard-side control logic performs the required per-access synchronization.

---

## 7. Mega II Compatibility Subsystem

### 7.1 Architectural role

Mega II is the principal Apple II compatibility ASIC.

It consolidates much of the functionality that earlier Apple IIe systems implemented with separate logic, including the conceptual functions of:

- IIe MMU behavior;
- IIe IOU behavior;
- Apple II timing / compatibility logic;
- legacy soft-switch support;
- standard Apple II video addressing and timing;
- Apple II slot and I/O compatibility functions;
- portions of character-generation and compatibility glue.

For the system architecture, Mega II should be thought of as a **complete Apple II-compatible environment embedded inside the IIgs**, with CYA synchronizing the 65C816 to it when required.

### 7.2 Functions represented by current project RTL

Parts of the Mega II-visible contract are already distributed through:

- `rtl/apple2_memory.v`
- `rtl/mmu/*`
- `rtl/softswitch.v`
- `rtl/onboard_io.v`
- `rtl/apple2_video.v`
- `rtl/apple2_video/*`

The current module boundaries are implementation choices and do not imply that the original motherboard had corresponding discrete blocks.

### 7.3 Legacy video

Mega II provides the inherited Apple II display behavior:

- 40-column text;
- 80-column text;
- lo-res;
- hi-res;
- double hi-res;
- mixed modes;
- associated memory addressing;
- video counters and blanking behavior relevant to software.

The pixel-format architecture is documented in
`apple2-standard-video-reference.md`.

The current FPGA renderer converts these Apple display modes to VGA. That conversion is an implementation layer and does not redefine the Apple display architecture.

---

## 8. Video Graphics Controller and Video Output

### 8.1 VGC architectural role

The IIgs VGC provides IIgs-specific video functions including:

- Super Hi-Res display behavior;
- border/color controls;
- VGC-visible video registers;
- scan-line control;
- palette use;
- relevant video interrupts;
- interaction with Mega II legacy video;
- software-visible horizontal/vertical timing information as defined by the machine.

The detailed VGC contract will be documented in
`apple2gs-vgc-reference.md`.

### 8.2 Project VGA output

The physical project output is deliberately different from a stock IIgs.

The output contract is:

- VGA 640×480;
- 60-Hz class timing;
- 25.175-MHz pixel clock;
- mapping/scaling defined by `docs/docs_design/apple2_video_design.md`.

The FPGA video subsystem may independently read display data without reproducing the original physical Mega II DRAM contention.

This does not permit the project to change:

- Apple-visible framebuffer layout;
- soft-switch semantics;
- palette semantics;
- video counters exposed to software;
- scan-line interrupt semantics;
- visible Apple pixel/color meaning.

---

## 9. Memory Organization

### 9.1 CPU address space

The 65C816 exposes a 24-bit address space.

The ROM 03 system architecture includes:

- Apple II-compatible banks `$00/$01`;
- mirrored/compatibility regions in `$E0/$E1`;
- fast-side system RAM;
- expansion RAM;
- ROM;
- I/O space;
- Language Card-compatible mapping;
- shadowed video and compatibility regions;
- Super Hi-Res display memory;
- slot firmware and expansion-ROM windows.

Detailed mapping belongs in
`apple2gs-memory-reference.md`.

### 9.2 Apple II main/auxiliary semantics

Apple IIe compatibility requires preservation of:

- main versus auxiliary memory;
- RAMRD;
- RAMWRT;
- ALTZP;
- 80STORE;
- PAGE2 interactions;
- Language Card banking and pre-write behavior;
- internal/slot ROM selection.

The existing
`apple2-memory-reference.md`
remains the compatibility-layer reference and should not be expanded into the entire IIgs memory specification.

### 9.3 Sound RAM

DOC sound RAM is a separate sound resource and is not treated as normal directly addressed 65C816 system RAM.

CPU access to sound RAM occurs through the IIgs sound interface and must preserve the original Sound-GLU/DOC-visible behavior.

### 9.4 ROM 03 image storage, banked bootstrap ROM, and write gate

The Apple FPGA project does **not** keep the complete ROM 03 firmware image in FPGA block ROM.

The complete ROM 03 image is stored in SDRAM in the physical locations assigned by the project's IIgs ROM mapping. Once bootstrap is complete, every normal 65C816 access to ROM space is translated to that SDRAM-backed ROM image.

The small FPGA `bootrom` is a separate implementation resource used only during reset/bootstrap. From the **65C816 point of view it is not a separate address space**. It is banked/overlaid into the normal ROM-visible address region, and the memory controller selects the bootstrap BRAM as the read source for the required reset-vector and bootstrap-code addresses.

Thus the CPU always uses normal ROM logical addresses; the memory controller decides whether the backing source is:

- the bootstrap ROM while bootstrap mode is active; or
- the SDRAM-resident ROM 03 image after handoff.

The bootstrap ROM itself remains read-only.

#### Bootstrap ROM-load write gate

Because the actual ROM 03 image must be populated into SDRAM before normal execution begins, the memory controller provides a **bootstrap-only ROM write gate**.

While bootstrap mode is active:

- reads from ROM logical addresses are resolved through the bootstrap overlay where required;
- writes to the ROM 03 logical address range are **not discarded**;
- those writes are translated to the underlying SDRAM locations assigned to the ROM 03 image;
- writes never modify the bootstrap BRAM itself.

This allows bootstrap firmware to copy the ROM 03 image using ordinary 65C816 stores to the same logical ROM space that will later be read as ROM.

The write gate is enabled only for the bootstrap-loading phase. It is a project-only privileged state and is **not** the authentic IIgs/Apple-II compatibility `ROMWRT` mechanism. At handoff it is disabled, restoring normal read-only ROM semantics.

The resulting state model is:

```
EXTERNAL RESET
    |
    +--> bootstrap overlay = ON
    +--> ROM-load write gate = ON
    |
    v
BOOTSTRAP
    ROM reads  -> bootstrap BRAM where overlaid
    ROM writes -> underlying SDRAM ROM03 backing store
    |
    | complete ROM03 image loaded and validated
    v
HANDOFF
    bootstrap overlay = OFF
    ROM-load write gate = OFF
    |
    v
RUN
    ROM reads  -> SDRAM-backed ROM03 image
    ROM writes -> blocked / ignored per authentic ROM semantics
```

A later external reset re-enters bootstrap mode and re-enables both the overlay and the ROM-load write gate.

The CPU must never observe a partially loaded ROM 03 image as the normal ROM source.

### 9.5 Bootstrap raw-storage service

Bootstrap firmware must be able to obtain the ROM 03 image **before normal IIgs/ProDOS firmware is available**.

Therefore the project hard-drive/storage controller requires a bootstrap-only **raw-data backdoor** that is independent of the normal ProDOS 8 MLI-facing firmware path.

The bootstrap path must permit the boot ROM code to:

- request raw storage blocks containing the ROM 03 image;
- read the returned bytes without requiring ProDOS, GS/OS, or the normal slot firmware stack to be running;
- store those bytes through the ROM-load write gate into the SDRAM-backed ROM 03 region.

The raw-storage service is a **project extension**, not authentic IIgs hardware and not part of the standard ProDOS-visible block-device contract.

Its exact registers/protocol remain a design task for the hard-drive controller / peripheral-service architecture, but it must obey two architectural rules:

1. it must be usable immediately after external reset while the bootstrap ROM is active;
2. it must not be required for ordinary hard-drive operation after the ROM 03 handoff.

The existing Phase-1 hard-drive controller and firmware remain the normal ProDOS 8 block-device implementation; the raw bootstrap service is an additional privileged/backdoor path used only to populate ROM 03.

The exact ROM 03 logical-to-SDRAM map and the exact bootstrap-overlay decode belong in
`apple2gs-memory-reference.md`.

---
## 10. Expansion Slots, Internal Ports, and Slotmaker

### 10.1 Seven logical Apple II slots

The IIgs preserves the Apple II seven-slot programming architecture.

This includes:

- per-slot I/O select regions;
- `$Cn00` slot firmware pages;
- shared `$C800-$CFFF` expansion-ROM space;
- `$CFFF` release behavior;
- IRQ/NMI participation;
- /INH behavior;
- DMA capability;
- Apple II-compatible PH0 slot timing.

### 10.2 Internal ports

The IIgs also provides internal motherboard ports/functions that share logical slot identities with external slots.

Thus the machine can conceptually contain:

- seven external expansion slots;
- seven internal port personalities;
- only one selected personality for a given logical slot at a time.

ROM 03 firmware and GS/OS provide more sophisticated support for locating and arbitrating such devices.

### 10.3 Slotmaker

Slotmaker is the motherboard logic that generates the Apple II-family slot select/control signals from the system decode.

Its architectural contract is documented by Apple hardware references, technical procedures, slot-interface documentation, and schematics. The dedicated slot reference must extract and normalize that documented behavior, including:

- slot/device select generation;
- internal versus external slot selection;
- slot ROM selection;
- timing relative to PH0;
- IRQ/NMI/DMA integration;
- interaction with CYA/Mega II.

This is a documentation-extraction task, not an unresolved system-architecture question.

Detailed behavior belongs in
`apple2gs-expansion-slots-slotmaker-reference.md`.

### 10.4 Project peripheral phases

The first project hard-drive implementation is an Apple IIe-compatible expansion-slot ProDOS 8 block device. Its controller and firmware already exist; their detailed hardware/firmware interface is outside the scope of this system-level document and belongs in the peripheral/design documentation.

A later phase will document and evaluate SmartPort.

Those project peripherals must use the same slot architecture rather than inventing an unrelated CPU-visible bus.

---

## 11. Motherboard I/O and Native Peripherals

### 11.1 I/O-page principle

The IIgs keeps the Apple II `$C0xx` I/O model and extends it with IIgs-native registers.

The future
`apple2gs-io-register-reference.md`
will become the canonical address-level reference.

At system level the important rule is:

> Every CPU-visible motherboard register belongs to one clearly defined subsystem, even when the RTL implementation combines several subsystems in one module.

### 11.2 IWM disk controller

The IWM is the ROM 03 motherboard floppy-controller architecture.

It supports both Apple II compatibility and IIgs disk functionality.

The final FPGA architecture is expected to use:

```
65C816
  |
  v
accurate IWM-visible FPGA state/timing
  |
  v
buffered track/media interface
  |
  +--> MCU + SD-card virtual media
  |
  +--> optional future real-drive backend
```

The MCU loads whole tracks or substantial track segments into FPGA buffering.

The MCU must not be part of the timing-critical CPU-to-IWM handshake.

The current `io_disk_ii` SPI-fed nibble design is therefore considered transitional and is not the final IIgs disk architecture.

### 11.3 ADB / keyboard / mouse

The ROM 03 system includes an intelligent ADB/keyboard path.

The FPGA must reproduce the authentic CPU-visible ADB/GLU behavior:

- motherboard registers;
- status;
- data buffering;
- interrupts;
- reset-visible state;
- firmware-visible timing.

The external MCU may emulate:

- ADB keyboard devices;
- ADB mouse devices;
- physical ADB protocol;
- USB keyboard/mouse conversion;
- other project input sources.

The firmware must not be able to distinguish that implementation from the expected ROM 03 hardware interface.

### 11.4 SCC serial subsystem

The system contains a Z8530-family SCC interface for the built-in serial ports.

The SCC architecture must preserve:

- channels A/B;
- control/data register access;
- clocking and baud-generation behavior relevant to software;
- interrupts;
- port routing;
- AppleTalk-relevant behavior.

Detailed specification belongs in
`apple2gs-scc-serial-reference.md`.

### 11.5 RTC and parameter storage

ROM 03 includes a battery-backed clock/parameter-storage subsystem.

The architectural reference must preserve:

- CPU-visible clock registers/protocol;
- transfer sequencing;
- persistent parameter data;
- firmware-visible RTC behavior.

The actual time source may be supplied by the external MCU if the FPGA preserves the authentic CPU-facing protocol.

### 11.6 Game I/O

The ROM 03 game-I/O architecture includes:

- pushbuttons;
- four paddle channels;
- paddle trigger;
- annunciator-compatible control where applicable;
- speaker behavior;
- game-port-visible signals.

Cassette input/output is not part of the project ROM 03 target.

#### Paddle project implementation

The MCU supplies reference values derived from:

- ADC readings;
- USB controller state;
- another external input source.

The FPGA owns the timing.

On `$C070` trigger, each paddle must reproduce the real RC-equivalent elapsed-time pulse independent of CPU execution speed.

---

## 12. Sound Subsystem

### 12.1 Digital architecture

The IIgs sound subsystem includes:

- Ensoniq 5503 DOC;
- dedicated sound RAM;
- Sound GLU / CPU-facing control;
- oscillator and waveform state;
- sound interrupts;
- CPU access to DOC and sound RAM;
- motherboard volume/control behavior.

The detailed digital architecture belongs in
`apple2gs-sound-doc-reference.md`.

### 12.2 Analogue output

The project hardware intends to reproduce the original IIgs-style analogue op-amp output circuitry rather than replace it with a generic FPGA audio codec path.

The architecture reference must document the original digital-to-analogue boundary sufficiently for the hardware design to clone the relevant output stage.

---

## 13. Interrupt and DMA Architecture

### 13.1 Interrupts

The complete motherboard architecture must account for interrupt sources including, as applicable:

- VBL;
- scan-line;
- one-second / periodic system timing;
- Mega II mouse-related events;
- ADB;
- SCC;
- DOC;
- slots;
- other motherboard interrupt sources documented by ROM 03 hardware.

The ordinary maskable interrupt sources are aggregated onto the 65C816's single maskable `/IRQ` input. `/NMI` remains a separate processor input/path and must not be conflated with IRQ aggregation.

The system must reproduce the documented ROM 03 behavior for:

- enable state;
- pending/status state;
- aggregation onto `/IRQ`;
- acknowledge/clear behavior;
- separate `/NMI` routing where applicable;
- reset state.

These behaviors are documented hardware semantics to be extracted into the detailed interrupt reference, not an open system-level architectural choice.

Detailed behavior belongs in
`apple2gs-interrupt-dma-reference.md`.

### 13.2 DMA

DMA is part of the complete IIgs motherboard target.

The architecture must support the real expansion-slot concept of:

- CPU suspension;
- external bus ownership;
- DMA bank selection;
- memory access by the DMA master;
- interaction with slot timing;
- documented IIgs DMA quirks.

Apple documents the electrical acquisition/release timing of `/DMA` relative to PH0 and the address-valid requirements for DMA masters. Those timings are fixed slot-interface requirements to reproduce; they are not an unresolved design choice.

The presence or absence of physical expansion connectors on an initial PCB does not remove DMA from the architectural specification.

---

## 14. FPGA / MCU Service Architecture

### 14.1 Principle

The project uses an external high-speed MCU as a service processor for slow or externally sourced functions.

The FPGA/MCU boundary is governed by:

> The 65C816 must never depend on MCU firmware responding in real time to an ordinary motherboard register access.

### 14.2 FPGA-owned functions

The FPGA owns anything whose immediate timing/state is visible to the CPU, including:

- CPU-visible motherboard registers;
- read/write side effects;
- interrupt latches;
- paddle timers;
- IWM register/state/timing logic;
- slot decode;
- DMA state;
- buffering/FIFOs at the CPU boundary;
- ADB CPU-facing register behavior;
- other timing-critical motherboard state machines.

### 14.3 MCU-owned services

The MCU may own or provide:

- keyboard/mouse event generation;
- external ADB device emulation;
- ADC sampling;
- USB input conversion;
- SD-card access;
- virtual floppy image storage;
- track-buffer filling/flushing;
- virtual hard-drive block storage;
- RTC time source;
- configuration and user-interface services.

### 14.4 SPI service bridge

The existing `onboard_io` SPI interface is a useful prototype but is not assumed to be the final peripheral-service transport.

The future bridge should be a general buffered **peripheral GLU / MCU service bridge** with:

- endpoint identification;
- event/status reporting;
- small FIFOs for asynchronous data;
- burst/block transfers;
- track-buffer and block-storage transfer support;
- sufficient flow control that MCU latency cannot violate motherboard timing;
- optional request/interrupt signalling from FPGA to MCU.

The exact protocol belongs in the project extension/design documentation, not in the authentic Apple architecture definition.

---

## 15. Relationship to Current RTL

The current repository already implements a useful subset of the eventual system.

### 15.1 Current top-level integration

`rtl/apple2_top.v` currently integrates:

- `apple2_memory`
- `apple2_video`
- `softswitch`
- `onboard_io`
- `spi_flash_master`

This is a development-stage integration topology, not the final ROM 03 architecture.

### 15.2 Current memory/MMU RTL

`rtl/apple2_memory.v` and `rtl/mmu/*` currently provide:

- logical-to-physical translation;
- SDRAM access;
- CPU/video arbitration;
- legacy video address generation;
- SHR fetch sequencing;
- transitional bootstrap-ROM support;
- portions of Apple IIe/IIgs memory-control behavior.

The current RTL still routes normal ROM-selected reads directly to the small `bootrom` block. That behavior is transitional and does **not** represent the final architecture. The final memory subsystem must:
- select the bootstrap ROM only while the reset-time overlay is enabled;
- route bootstrap-time writes to ROM logical addresses into the underlying SDRAM ROM 03 backing store while the ROM-load write gate is enabled;
- close that write gate at handoff;
- source all later ROM reads from the SDRAM-resident ROM 03 image.

They must eventually be reviewed against:

- `apple2-memory-reference.md`
- `apple2gs-memory-reference.md`
- `apple2gs-core-bus-and-timing-reference.md`

### 15.3 Current soft-switch RTL

`rtl/softswitch.v` currently contains a mixture of:

- IIe memory soft switches;
- standard video switches;
- some IIgs video registers;
- shadow/speed-related state;
- Language Card controls;
- project banking controls.

It must not be treated as proof of the correct IIgs I/O map.

The future
`apple2gs-io-register-reference.md`
will be authoritative.

### 15.4 Current onboard-I/O RTL

`rtl/onboard_io.v` and its submodules currently include development implementations of:

- keyboard;
- paddles;
- buttons;
- speaker/cassette-era logic;
- MCU SPI interface;
- communication channels;
- Disk II-style controller.

Several of these require replacement or revision for ROM 03:

- cassette behavior is removed;
- paddle timing must become RC-equivalent elapsed-time timing;
- keyboard input evolves toward authentic ADB/GLU behavior;
- the Disk II-style nibble service evolves toward accurate IWM + track buffering;
- the SPI interface evolves toward the general MCU service bridge.

### 15.5 Current video RTL

`rtl/apple2_video.v` and `rtl/apple2_video/*` already define the project VGA renderer.

The renderer is allowed to use an FPGA-appropriate fetch model provided the Apple-visible video architecture remains correct.

### 15.6 SPI flash master

`rtl/spi_flash_master/*` is a project-specific peripheral and is **not** part of a stock ROM 03 motherboard.

It belongs in
`apple-fpga-extension-architecture.md`.

---

## 16. Architectural Ownership Matrix

| Function | Authentic ROM 03 owner/concept | Project implementation direction | Detailed reference |
|---|---|---|---|
| CPU execution | 65C816 | external accurate Verilog core | CPU datasheet + bus/timing ref |
| CPU/memory control | CYA | MMU + bus/timing + control RTL | `apple2gs-core-bus-and-timing-reference.md` |
| IIe memory compatibility | Mega II/CYA | `apple2_memory`, MMU, soft switches | `apple2-memory-reference.md` |
| 24-bit IIgs memory map | CYA/system logic | memory/MMU RTL | `apple2gs-memory-reference.md` |
| ROM 03 firmware storage | physical ROM on original machine | SDRAM-backed ROM image after bootstrap | `apple2gs-memory-reference.md` |
| Reset bootstrap ROM | project-only resource | small FPGA ROM overlay at normal CPU ROM addresses | extension/design docs + memory reference |
| ROM-load write gate | project-only resource | bootstrap-only writes to SDRAM-backed ROM03 region | memory reference + design docs |
| Bootstrap raw storage read | project-only resource | hard-drive/storage backdoor used before ProDOS | extension/design docs |
| Legacy video | Mega II | video/MMU RTL | `apple2-standard-video-reference.md` |
| SHR video | VGC | video/MMU RTL | `apple2gs-super-hires-reference.md`, future VGC ref |
| Physical display output | RGB/composite hardware | VGA 640×480@60 | `apple2_video_design.md` |
| I/O page | Mega II/CYA/native devices | distributed FPGA register blocks | future I/O-register ref |
| Slots | Mega II + Slotmaker/CYA interface | future slot RTL | future slot/Slotmaker ref |
| DMA | IIgs slot/CYA architecture | future authentic DMA RTL | future interrupt/DMA ref |
| Floppy controller | IWM | accurate FPGA IWM + buffered backend | future IWM ref |
| Virtual floppy media | not original hardware | MCU + SD + FPGA track buffers | extension architecture |
| ADB CPU interface | keyboard GLU/controller | authentic FPGA-visible interface | future ADB ref |
| ADB devices | keyboard/mouse/controller | MCU emulation permitted | future ADB ref |
| Serial | SCC | future SCC RTL | future SCC ref |
| Sound | DOC + Sound GLU | future authentic digital block | future sound/DOC ref |
| Sound RAM | dedicated DOC RAM | FPGA/external memory behind sound interface | future sound/DOC ref |
| Analogue audio | IIgs output electronics | clone original op-amp topology | hardware design + sound ref |
| RTC | IIgs RTC/interface logic | authentic FPGA interface, MCU time source allowed | future RTC ref |
| Paddles | hardware RC timer | FPGA hardware-time timer, MCU values | future game-I/O ref |
| Hard drive Phase 1 | Apple II expansion card model | ProDOS 8 block-device card + MCU/SD | future expansion/extension refs |
| SmartPort | Apple firmware/device standard | future phase | future SmartPort documentation |
| SPI flash master | none | project extension | extension architecture |

---

## 17. System Timing Classes

This document uses the following conceptual timing classes.

### 17.1 Fast CPU/memory cycle

Used for ordinary FPGA system-memory accesses where no authentic peripheral timing constraint applies.

System memory is attached to the FPGA SDRAM/memory controller and is not divided into physical fast/slow memory classes by the implementation. Ordinary system-memory accesses, including the project's accelerated `$E0/$E1` RAM accesses, complete according to the CPU/core and FPGA memory-controller design.

### 17.2 Authentic slow I/O cycle

Used where the real IIgs synchronizes the CPU to the 1.024-MHz-side I/O environment.

This includes onboard peripheral I/O and expansion-slot I/O in the `$C0xx` environment, except documented fast-side exceptions. The FPGA bus controller supplies the synchronization/wait state; firmware is not required to switch the whole CPU to 1 MHz before each access.

The exact address table and phase timing belong in the bus/timing and I/O-register references.

### 17.3 Expansion-slot cycle

Uses Apple II / IIgs slot timing and must remain compatible with real expansion-card expectations.

The slot PH0 domain is architecturally distinct from the variable 65C816 PH2 cycle timing.

### 17.4 Hardware-time peripheral event

Some devices depend on elapsed hardware time rather than CPU-cycle count.

Examples include:

- paddle RC timing;
- IWM bit-cell/media timing;
- serial baud clocks;
- ADB protocol timing;
- video scan timing;
- RTC timekeeping.

Such state must not be accelerated merely because the CPU or FPGA memory is fast.

### 17.5 Accelerated `$E0/$E1` ordinary RAM

The real motherboard treats these banks as slow-side memory.

The project intentionally allows ordinary RAM accesses in these banks to run at the normal FPGA memory rate.

If later compatibility testing demonstrates a need, wait-state logic must be addable without changing address translation.

---

## 18. Verification Implications

System-level verification should eventually prove:

1. CPU-visible ROM 03 address ownership is correct.
2. Apple IIe compatibility modes remain correct.
3. CYA-visible registers and documented reset states match ROM 03 behavior; genuinely undocumented, non-critical reset state defaults to zero.
4. `$C0xx` slow-I/O timing is applied where required.
5. documented fast-side I/O exceptions remain fast.
6. external slot timing matches Apple II / IIgs expectations.
7. `$E0/$E1` functional mapping is authentic despite accelerated ordinary RAM latency.
8. video fetch implementation does not alter CPU-visible screen semantics.
9. maskable interrupt sources aggregate onto `/IRQ` and clear according to documented ROM 03 semantics, while `/NMI` remains a separate path.
10. DMA transfers acquire/release the bus and meet the documented IIgs slot-interface timing requirements.
11. ADB firmware sees authentic register/status behavior even when the MCU supplies devices.
12. paddle timing follows real elapsed-time behavior.
13. IWM timing is FPGA-local and independent of MCU service latency.
14. virtual media buffering cannot underrun during normal supported operation.
15. SCC/DOC/RTC behavior is not dependent on MCU response latency at the CPU register boundary.
16. project extensions cannot accidentally mask or redefine authentic motherboard addresses.
17. external reset enables the bootstrap-ROM overlay before the 65C816 reset-vector fetch.
18. the complete ROM 03 image is loaded into its SDRAM-mapped ROM region before the bootstrap overlay is disabled.
19. after handoff, every ordinary ROM-space read is served from SDRAM rather than from the bootstrap ROM.
20. CPU writes cannot modify the SDRAM-backed ROM image under normal authentic ROM semantics.
21. during bootstrap, ROM-space writes are accepted only through the enabled ROM-load write gate and update the underlying SDRAM ROM 03 backing store.
22. bootstrap-time ROM reads resolve through the banked bootstrap overlay at the normal CPU ROM addresses.
23. the raw hard-drive/storage bootstrap service can supply the ROM 03 image without depending on ProDOS or normal slot firmware execution.

---

## 19. Remaining Open System-Level Questions

Most system behavior is documented ROM 03 hardware and should be treated as a specification-extraction task rather than an architectural question.

The following remain genuinely open:

1. **IWM virtual-media representation.** Exact track-buffer representation:
   - raw bit cells;
   - transition timing;
   - encoded bytes/nibbles;
   - another low-level representation.

2. **Real floppy-drive backend scope.** Whether real 3.5-inch / 5.25-inch drive hardware will be supported by the first physical board or only by a later backend.

3. **FPGA/MCU service bridge.** Final SPI framing, endpoint scheme, FIFO sizes, burst rules, flow control, and FPGA-to-MCU request signalling.

4. **SmartPort future phase.** Whether a future SmartPort hard-drive implementation should appear as an expansion-slot device or another ROM 03-compatible internal/disk-port personality.

The following are **decided or documented**, not open:

- ordinary FPGA system memory has no artificial slow-memory class;
- ordinary `$E0/$E1` RAM accesses have no wait state in the current target; wait-state support may be added later only if compatibility testing demonstrates a need;
- onboard peripheral and expansion-slot I/O use authentic 1.024-MHz-side synchronization;
- ROM 03 memory mapping and shadowing are documented IIgs behavior to be extracted into the memory reference;
- CYA register behavior/reset follows documented ROM 03 hardware; genuinely undocumented, non-critical reset state defaults to zero;
- ordinary maskable interrupt sources aggregate onto the 65C816 `/IRQ` input, with `/NMI` kept as a separate path;
- DMA ownership and electrical timing are documented slot-interface behavior;
- Slotmaker select relationships are documented hardware behavior to be extracted into the dedicated slot reference;
- the Phase-1 ProDOS 8 hard-drive controller/firmware already exists and its internal interface is outside this system-level document.

These remaining questions do not prevent the top-level architecture from being considered defined.

---

## 20. Companion Architecture References

### Existing

- `documentation-plan.md`
- `apple2-memory-reference.md`
- `apple2-standard-video-reference.md`
- `apple2gs-super-hires-reference.md`
- `apple2-disk-ii-reference.md`
- `soft-switches-reformatted.md` — transitional only; not authoritative

### Planned

- `apple2gs-core-bus-and-timing-reference.md`
- `apple2gs-memory-reference.md`
- `apple2gs-io-register-reference.md`
- `apple2gs-interrupt-dma-reference.md`
- `apple2gs-expansion-slots-slotmaker-reference.md`
- `apple2gs-vgc-reference.md`
- `apple2gs-character-generator-reference.md`
- `apple2gs-iwm-reference.md`
- `apple35-drive-reference.md`
- `apple2gs-adb-reference.md`
- `apple2gs-game-io-reference.md`
- `apple2gs-scc-serial-reference.md`
- `apple2gs-sound-doc-reference.md`
- `apple2gs-rtc-reference.md`
- `apple-fpga-extension-architecture.md`

---

## 21. Primary Sources

The following primary or near-primary Apple documentation should be used to validate this document and its descendants:

1. **Apple IIgs Hardware Reference**, Apple Computer.
2. **Apple IIgs Firmware Reference**, Apple Computer.
3. **Apple IIgs Technical Procedures**, ROM 03 / 1 MB logic-board material.
4. **Apple IIgs Technical Note #26 — ROM Revision Summary.**
5. **Apple IIgs Technical Note #39 — Mega II Video Counters.**
6. **Apple IIgs Technical Note #68 — Tips for I/O Expansion Slot Card Design.**
7. **Apple IIgs Technical Note #69 — The Ins and Outs of Slot Arbitration.**
8. Apple IIgs technical notes for SCC, sound, SmartPort, DMA, and other subsystem-specific behavior.
9. Component documentation for the 65C816, IWM, Z8530 SCC, and Ensoniq 5503 DOC where Apple documentation delegates details to the component.

Secondary reverse-engineering references and emulator source may be used to resolve ambiguity but should not silently override Apple primary documentation.

---

## 22. Architecture Rule

The project should preserve this distinction throughout all later work:

> **Authentic ROM 03 behavior is the specification; FPGA implementation may remove physical constraints only when the resulting difference is deliberate, documented, and does not violate a required software/peripheral compatibility contract.**

For this project specifically:

- authentic `$C0xx` and slot timing is required;
- ordinary `$E0/$E1` RAM is intentionally accelerated unless later compatibility testing proves otherwise;
- video memory fetch is implemented for VGA rather than by recreating physical Mega II DRAM contention;
- MCU services are asynchronous behind FPGA-owned authentic register/state/timing boundaries.
