# External floppy controller — synchronous serial interface

**Project:** Apple CPLD Emulator / retro-fpga  
**Status:** Architecture decision, 2026-12-26. Interface design baseline; not yet implemented or hardware-qualified.  
**Initial target:** Apple IIe FPGA (Cyclone V), Slot 6, 140 KiB Disk II media.  
**Reuse targets:** Cyclone IV portable Apple IIe and the Macintosh 800K cartridge-drive project (IWM profile).

## 1. Design decision and motivation

Build an intelligent external floppy drive/controller, using a dedicated MCU (RP2350B preferred for the prototype), connected directly to the FPGA by a small, synchronous, SPI-like serial interface and separate control lines.

The serial connection transports **raw encoded media data**, not CPU register accesses, sectors, filesystem operations or disk-image files. The control lines carry the interpreted state of the emulated computer's disk controller. The external MCU translates these states into the selected drive's internal signalling, head position, simulated rotation, read/write operation and cartridge/image selection.

The initial Apple II profile targets a nominal 250 kbit/s media bitstream. A 500 kbit/s synchronous link is the initial link-rate design target, providing headroom rather than changing the nominal media rate.

This replaces the earlier proposed network-floppy data path for this design. A network-management facility could be added to the external drive independently in the future, but must never be required for real-time floppy operation.

### Goals

- No floppy-image access to the Apple system SDRAM, no shared-DRAM arbitration changes.
- No floppy data path through the main system RP2040 (or future RP2350B), IOMEM, Ethernet or USB-host firmware.
- Small FPGA CPU-facing frontend, independent of physical media and filesystem.
- Dedicated drive-side processor and storage, with local caching and deterministic streaming.
- Removable 3D-printed 3.5-inch-style cartridges that can represent 5.25-inch Apple II images or Macintosh images, depending on the drive profile.
- Support two logical drives and a physical image selector without rebooting the computer.
- Common electrical and serial interface for Apple II and Macintosh; machine-specific control mapping and timing kept in profiles.

Out of scope for this decision: final PCB, enclosure, MAC/network management, physical connector pin assignment, detailed PIO/RTL implementation, and automatic support for every protected disk format.

## 2. Architectural partition

```text
 Apple IIe FPGA (Cyclone V / Cyclone IV)
 +--------------------------------------------------+
 | CPU bus / Slot 6 ROM and soft-switch decoding     |
 | Phase, drive, motor, Q6/Q7 and status latches     |
 | CPU-visible data latch / bit-cell timing logic   |
 | Small serial frontend (optional elastic FIFO)    |
 +--------------------------------------------------+
      | CTRL[6:0], XFER_EN, SCLK         |
      | DICO =========================> |
      | DOCI <========================= |
      | READY, WR_PROTECT <-------------|
 +--------------------------------------------------+
 | Dedicated external disk-controller MCU (RP2350B)  |
 | PIO / DMA / deterministic serial engine           |
 | Profile-specific interpretation of control lines |
 | Head position, rotation, encoding, write capture |
 | Drive 1 and Drive 2 image/cache management        |
 | Cartridge storage, physical selector, persistence|
 +--------------------------------------------------+
```

Directions in this document are relative to the FPGA **controller** and the external **disk** unit. The latter contains the intelligence and the removable storage, and can present two logical drives to the host. A dual-bay unit is a natural first implementation; compatibility with two separate physical units would require an explicit bus/connector topology and electrical isolation and is not implied by the logical drive-select bit.

| FPGA frontend | External disk/controller |
| --- | --- |
| Local CPU bus decode and boot ROM integration | Cartridge insertion, image selection and image parsing |
| Local soft-switch state, including phase, drive, motor and Q6/Q7 | Interprets control signals according to selected machine profile |
| Return CPU-visible data and status without remote register transactions | Maintains independent head position and media state for each drive |
| CPU-facing latch/load/shift and synchronization behavior required by software | Rotational timing, encoded track generation, raw read stream and write capture |
| Serial transmit/receive, clock generation and any small elasticity buffer | PIO/DMA streaming, local image/track buffers and storage commit |

The FPGA should not reproduce the complete physical Disk II card component by component. It does, however, have to reproduce the observable CPU-side semantics. In particular, the software-visible latch, partial-byte shifting, Q6/Q7 side effects, write-load timing and sync-byte handling cannot be removed merely because the external device generates the encoded media stream. The minimum RTL needed for these semantics will be determined by tests. A behavioral equivalent is acceptable; omitting required behavior is not.

The serial path is independent of the CPU's execution rate (normal or accelerated, if enabled). Changing CPU speed must not change the nominal floppy bit-cell clock.

## 3. Common electrical interface

### 3.1 Signal names and proposed logical allocation

| Signal | Direction | GPIOs | Function in common interface |
| --- | --- | ---: | --- |
| `SCLK` | Controller → Disk | 1 | Controller-generated synchronous transfer clock |
| `DICO` | Controller → Disk | 1 | **Disk Input, Controller Output** — raw serial write data |
| `DOCI` | Disk → Controller | 1 | **Disk Output, Controller Input** — raw serial read data |
| `CTRL[3:0]` | Controller → Disk | 4 | Profile-specific controls (Apple II stepper phases) |
| `CTRL[4]` | Controller → Disk | 1 | Profile-specific control (Apple II drive selection) |
| `CTRL[5]` | Controller → Disk | 1 | Profile-specific control (Apple II motor enable) |
| `CTRL[6]` | Controller → Disk | 1 | Profile-specific control (Apple II read/write direction) |
| `XFER_EN` | Controller → Disk | 1 | Explicit transfer window / serial enable |
| `READY` | Disk → Controller | 1 | Selected medium and stream ready; not per-byte acknowledgement |
| `STATUS0` / `WR_PROTECT` | Disk → Controller | 1 | Profile-specific status return (Apple II write protection) |
| **Total baseline** | | **13** | Excludes power/ground, optional reset or further status returns |

These are logical signals, not final connector pin assignments. For the Apple II profile, direction is already contained in CTRL[6], so a separate direction signal is unnecessary. An optional media-change, additional status or reset line can be allocated if a future profile requires it.

The current Cyclone V baseboard is reported to have three front connectors with 32 GPIOs total. Reserving four for the separate RTC interface leaves 28 candidate GPIOs. The baseline disk interface needs 13, leaving 15 unallocated in this preliminary budget. Verify actual connector assignments, existing QSF usage, voltage banks, ground/power availability and physical connector capacity before wiring. Differential pairs, grounds and shields consume cable/connector contacts even when they do not consume extra FPGA GPIOs. The RTC is not part of the disk protocol.

### 3.2 Electrical approach

- Prototype with short 3.3 V logic-level connections and a common ground, after checking both endpoints.
- Production cable: use point-to-point differential drivers/receivers for DOCI, DICO and preferably SCLK (e.g. suitable RS-422-style unidirectional pairs). Separate transmit and receive pairs avoid direction turnarounds. Select transceivers and termination appropriate to cable length, edge rates, common-mode range and supply voltages.
- Control lines may remain single-ended for convenience; if 5 V signalling is selected, use suitable directional level translators and input receivers at the endpoints. Neither FPGA nor MCU 3.3 V I/O should be exposed directly to 5 V.
- Control/status polarities, reset defaults, connector contacts, power distribution, grounding, cable length, termination, ESD and unpowered-device behavior must be verified before manufacturing. Use safe pull/default states so reset, unplugging or power sequencing cannot inadvertently enable a write.
- A disconnected or unready drive must be treated as unavailable and write-inhibited.

The intended interface is a custom synchronous link, **not** a claim of plug compatibility with a vintage Apple II Disk II connector, a Macintosh external drive connector, or generic SPI peripherals.

## 4. Synchronous serial transport

### 4.1 Logical contract

DOCI and DICO carry individual raw encoded media bits in media order, not interpreted bytes. The external controller owns the media representation. The FPGA owns when bits are accepted/emitted to the CPU-facing emulation. No packet headers, command opcodes, addressing, UART start/stop bits, GCR decode on the wire, or per-byte register requests are required. Eight-bit grouping is an internal PIO/DMA implementation convenience only; no byte-alignment assumption is permitted at the interface.

Proposed first-prototype convention: SCLK idles low, transmitters update on falling edges and receivers sample on rising edges (SPI mode-0-like); the first bit is established before the first sampling edge. A qualified sampling edge while XFER_EN is asserted and READY is established transfers one valid bit in the selected direction. Synchronize READY and status into the FPGA clock domain and the control inputs into the MCU/PIO domain as appropriate; observe the agreed stable control window rather than sampling asynchronous transitions as data. DOCI is meaningful during read and DICO during write; the other line is ignored and may be driven to its defined idle level. No bus turnaround is required. Exact edge timing, setup/hold, startup bit, CDC and cable delay must be verified.

```text
 Read:   controller asserts the drive/control state and read direction
         disk prepares the selected raw track; READY is asserted
         controller asserts XFER_EN and clocks SCLK
         disk supplies DOCI on the agreed edges

 Write:  controller sets write direction and verifies readiness/protection
         controller asserts XFER_EN and clocks SCLK
         disk captures DICO on the agreed edges
         controller deasserts XFER_EN at a defined bit boundary

 Idle:   XFER_EN deasserted, SCLK idle, no accepted data bits
         phase/drive/motor controls remain independently meaningful
```

READY means that the disk can sustain the agreed stream without underrun or overrun. It is not a request to block individual CPU accesses. If the drive cannot sustain that guarantee, terminate/invalidate the stream and surface the appropriate emulated media behavior. Do not silently repeat, lose or invent valid bits. A mid-stream error must not be treated as successful writing.

Control state and direction must be stable across a transfer boundary; terminate the previous transfer before starting one for a new drive, track, or direction. Independent phase and motor control changes must still reach the drive even when SCLK is stopped. Specify maximum control propagation, status synchronization and transition latency in the detailed timing contract. A phase change does not necessarily move the virtual head: interpret the sequence in the external drive profile.

### 4.2 Media clock versus transport clock

For a nominal Apple II 5.25-inch 140 KiB disk:

| Parameter | Nominal design value |
| --- | ---: |
| Logical geometry | 35 tracks × 16 sectors × 256 bytes |
| Sector image size | 143,360 bytes (140 KiB) |
| Rotational speed | 300 RPM |
| Revolution time | 200 ms |
| Raw media bit-cell rate | 250 kbit/s (about 4 µs per bit) |
| Raw bits per nominal revolution | 50,000 (about 6,250 bytes if packed) |
| Initial serial link target | 500 kbit/s (2 µs per bit when clocked continuously) |

These are nominal design values; timing and track length can vary by format and disk image. The bitstream represents logical encoded media bit cells, including sync/gap and non-byte-aligned sequences, rather than analogue flux or drive-voltage pulses. The CPU-facing frontend must translate the logical cells into the timing/state expected by the machine's controller.

**A link capable of 500 kbit/s does not make the emulated disk rotate twice as fast.** The first implementation can clock one bit per media cell (approximately 250 kHz in this profile). If we actually clock at 500 kHz, transfer valid bits in qualified bursts and use a small elastic buffer with separate deterministic media-cell timing. The raw stream must not contain arbitrary padding bits. The stream must be consumed/emitted at the intended rotational rate; explicit transfer gating defines the valid bits. At 500 kbit/s the link has twice the nominal raw Apple II media data rate before idle/turnaround/flow overhead.

The simple one-bit-per-cell implementation is the first bring-up reference. Higher-speed/burst operation is a transport optimization, not required for first boot. In burst mode, bound FIFO depth/latency and define the prefetch, backpressure, write-drain, track-change and flush rules. Do not let ahead-of-time queued bits change which rotational position or track the CPU observes, or allow late writes to affect a different track.

The virtual media continues rotating while its motor is running, independently of XFER_EN and the transport clock. The read position must be derived from that rotation (or an equivalent timebase). Stopping the serial link must not freeze the emulated disk.

Do not hard-code the Apple II rate into the common transport. The Macintosh/IWM profile will require its own media timing and validation, and may require a higher link-clock capability. Nominal 500 kbit/s headroom is an Apple II target, not a claim of adequate Macintosh throughput.

## 5. Apple II / Disk II profile

### 5.1 Control mapping

| Common signal | Apple II interpretation (proposed active-high logical convention) |
| --- | --- |
| CTRL[3:0] | PH0–PH3, direct stepper phase levels |
| CTRL[4] | Drive select: 0 = D1, 1 = D2 |
| CTRL[5] | Motor enabled |
| CTRL[6] | Direction: 0 = read, 1 = write (derived from local controller state) |
| XFER_EN | Raw-data transfer window, asserted when the selected media stream is required |
| READY | Selected medium/stream ready |
| STATUS0 | Write protected (1); include safe write-inhibit if no media |
| DOCI | Raw read bitstream from the selected virtual track |
| DICO | Raw write bitstream to the selected virtual track |

Polarity is a proposed logical convention, not a finalized electrical pinout. The controller maps the Apple II state onto these signals. The drive interprets them as the external controller's own interface; it need not receive Apple soft-switch addresses or reproduce the original drive connector pinout.

### 5.2 Local Slot 6 address decoding

| Address | FPGA action |
| --- | --- |
| `$C0E0–$C0E7` | Clear/set each of the four phase latches (even/odd respectively) |
| `$C0E8 / $C0E9` | Motor off/on request |
| `$C0EA / $C0EB` | Select D1/D2 |
| `$C0EC / $C0ED` | Q6 low/high |
| `$C0EE / $C0EF` | Q7 low/high |

The four phase states, selected drive, motor state and effective data direction are sent as electrical control states. Motor spin-up/off delay and switching effects are to be faithfully modeled rather than inferred solely from the instantaneous motor line. The phase outputs represent phase-latch state directly, rather than a host-supplied track number. The external controller interprets valid phase sequences and keeps a position for each logical drive, including sub-track positions where supported.

Q6 and Q7 remain local to the FPGA. The intended high-level modes, subject to cycle-level verification, are:

| Q7 | Q6 | CPU-facing function |
| ---: | ---: | --- |
| 0 | 0 | Read data / data latch |
| 0 | 1 | Sense write protection |
| 1 | 0 | Write/shift |
| 1 | 1 | Load write latch |

These four states do not imply four external transfer directions. Only meaningful read/write mode, qualified transfers and other interpreted controls go across the cable. The status read and write-latch loads must complete locally and must not wait for a remote round trip.

Slot 6 boot ROM integration, CPU read/write timing and data latch/sequencer behavior are part of frontend validation. The local read latch should expose the correct partial-bit and high-bit-ready behavior, not simply deliver a completed byte every eight wire clocks. The CPU-facing write path must preserve the placement and timing of bits relative to virtual media rotation. Treat accurate read and write data-latch behavior as an acceptance criterion even if the required local RTL is slightly more complex than first expected.

## 6. External drive and removable media

The dedicated RP2350B is the preferred initial candidate because it has 520 KiB of SRAM and PIO/DMA suitable for deterministic serial transfers. Two 140 KiB plain sector images require 280 KiB, leaving about 240 KiB of nominal SRAM before firmware stacks, queues, encoded-track buffers and other allocations. Do not assume that two *fully encoded* images fit: track/nibble and bitstream formats can be much larger. Cache encoded active tracks or stream from local storage as required. Budget actual firmware SRAM and verify worst-case buffering; the Apple SDRAM is not a fallback.

Proposed media support progression:

1. Read-only 140 KiB sector image (known sector order; encode GCR and gaps on the external drive).
2. Writable sector images, with correct sector decoding and persistent commits.
3. Nibble/bitstream images and variable track lengths, including formats such as WOZ if required; do not claim arbitrary copy-protection support from a sector-image implementation.
4. Macintosh images under a separate drive profile.

The cartridge can use the 3.5-inch-style shell and removable-storage concept established for the Macintosh 800K project. Its physical form does not determine the logical format. The external drive may expose a selector for several images on a cartridge; image slot count, naming, physical sensing and mechanics are separate design decisions.

Each virtual drive retains its own head position, selected media, write-protection and dirty state. On eject or selector change:

- Mark the old stream unavailable before publishing new media.
- Stop accepting new writes to the old generation, finish/drain any accepted bits and commit pending writes to the correct old image.
- Only then attach the new image, prepare the relevant track, expose updated status and re-enable streaming at an appropriate emulated rotational position.
- If storage is physically removed before dirty data can be committed, retain recoverable pending data when possible and report failure; never redirect an old write to a new image.
- If write-protected, absent, reset or faulted, enforce write inhibition on both endpoints.

For first qualification, use a dedicated MCU development board and SD breakout with an image, without waiting for the printed cartridge or final drive PCB.

## 7. Reuse for Macintosh / IWM

The shared transport is intentionally independent of the host machine:

- Same SCLK, DOCI and DICO synchronous raw-data path.
- Same transfer qualification and readiness concept.
- Same physical cartridge concept and potentially same controller PCB.
- Profile-specific reassignment of CTRL[6:0] and STATUS0; further spare control/status GPIOs if necessary.
- Profile-specific software/PIO processing of encoded media, drive selection and status.

The Macintosh FPGA frontend would interpret the IWM register/soft-switch state instead of the Disk II Slot 6 state. Its control mapping may involve a different command/selection scheme, motor and head controls, status multiplexing and other IWM/drive-specific behaviors. The external firmware would decode that profile and expose Macintosh-compatible 800K media with the appropriate track geometry, bit-cell timing, encoding, variable rotational-speed behavior and write semantics.

Assign the final IWM mapping against the Macintosh project's actual IWM RTL and drive requirements. The Apple II phase/motor/direction pin meanings, 250 kbit/s rate, fixed geometry and Q6/Q7 table above are **not** a Macintosh specification. Reassigning the controls preserves the interface architecture; it does not by itself implement the IWM or make the two media formats interchangeable. Higher clock rates and additional status/control signals may be needed. Select a profile at configuration/firmware build time for the first prototypes; automatic profile negotiation is not required.

## 8. Implementation and verification plan

1. **Pin/clock contract:** establish front connector map against the current QSF and physical baseboard; reserve the four RTC GPIOs separately. Finalize polarities, safe states, SCLK edges, control/status turnaround, readiness and direction boundaries.
2. **RTL unit tests:** exercise Slot 6 decoding, Q6/Q7 changes on CPU cycles, phase sequences, drive and motor latches, write protection, bit-level data latch and write-load timing. Verify normal and accelerated CPU timing.
3. **Serial loopback and fixture:** test raw unaligned patterns, first/last bits, long runs of zero/one, gaps, clock pauses, direction transitions, reset and missing/failed drive. Measure errors, setup/hold, CDC and bit ordering. If using bursts, force FIFO underrun/overrun and test clean error handling.
4. **RP2350B firmware:** PIO/DMA prototype with deterministic timing, independent from storage latency. Validate read and write capture with generated test tracks, rotational continuity, rapid phase changes and two-drive selection. Measure SRAM usage and real-time margins.
5. **Read-only integration:** boot from Slot 6 with a known compatible image; exercise DOS 3.3 and ProDOS floppy reads, directory/data reads, track stepping and full-disk comparison. Compare CPU-visible behavior and stream traces against a known-good model and/or real hardware.
6. **Writable integration:** prove write-protect, sector and track writes, re-read after power cycle, track transitions, selector changes, physically absent media, and errors with dirty data. Verify independent D1/D2 head and media state.
7. **Hardware qualification:** use the existing [Cyclone V workflow](cyclone-v-workflow.md), update the actual board's pin assignments and timing constraints, inspect STA and fit, measure the external cable waveforms, and qualify differential transceivers before committing the PCB. Retest all existing system peripherals; the main RP2040/IOMEM path and SDRAM architecture should be unaffected.
8. **Macintosh adaptation:** define IWM profile mapping, qualify the required link rate, implement Macintosh-side media encoding and timing, test known 800K images and writes. Reuse the common interface instead of adding Macintosh-specific assumptions to the transport.

## 9. Decisions versus open engineering work

**Selected architecture:** direct synchronous raw serial transfer; DOCI/DICO nomenclature; separate clock and control signals; decoded control state rather than remote Apple register accesses; intelligent external disk controller; reuse across Apple II and Macintosh; no primary MCU or system SDRAM in the floppy data path.

**Proposed first implementation:** RP2350B, FPGA-generated SCLK, mode-0-like edges, nominal one-bit-per-cell clocking with 500 kbit/s initial link-rate capability, seven profile control lines, explicit transfer qualification, readiness and one status return, dual logical drives, local image caching and optional differential cable.

**Still to determine:** actual connector/pin map, topology for separate physical drives, electrical levels and transceivers, precise state/edge timing and CPU-facing latch/sequencer RTL, burst-mode buffer contract if used, image format policy, recovery behavior, final cartridge mechanics and the Macintosh IWM mapping/rates. No PCB, RTL, PIO firmware or hardware timing qualification is delivered by this architecture document.
