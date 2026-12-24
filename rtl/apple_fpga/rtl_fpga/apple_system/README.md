# Apple system control plane (FPGA port, initial source drop)

Derived from the proven `../../rtl_single` MAX II design at `2d64b72fbf6e08c66d52eb5eb9c98c57ded253d2`.
This folder is a separate implementation; do not link it together with
legacy CPLD modules. The existing CPLD and apple_vga_memory sources remain unchanged.

## Interface

`apple_system` is the CPU-side MMU/IOU, local-read mux, boot overlay, IOMEM,
SPI mailbox, direct SD controller, paddle and Apple switch logic. It contains neither CPU RTL nor
SDRAM/video RTL. Connect its `cpu_addr`, `cpu_rw`, `cpu_m1`, `cpu_wdata`,
`cpu_sdram_n`, `cpu_rdata`, `cpu_rdata_valid`, `cpu_done`, video controls,
`v_blanking`, `cpu_ready`, `cpu_rise_ce`, `cpu_fall_ce` directly to the
like-named apple_vga_memory ports. Use the same master `clk` and active-low
reset. CPU core address/RW/M1/write data must be stable before rise and
through fall; changes after fall are for the next cycle. Drive `core_valid=1`
for every externally requested bus cycle. The hardware CPU adapter derives
it from VPA/VDA and bank-zero qualification: `core_valid=0` means no CPU
PROM, IOU/MMU side effect, IOMEM, paddle or SDRAM access and no CPU
response. Physical video and refresh cadence continue, as does SPI
transport. DMA ownership is independent of CPU cycle validity.
Sample retained
`core_rdata` when valid; `core_done` is a one-clock completion pulse.
The CPU must stay reset until memory is ready; the phase in which ready
first asserts must not retire a CPU cycle, with the first owned cycle starting
at the next rise enable. The first integration must
verify startup alignment and CPU data/phase timing. No new divider, PH3,
DMA gate, desktop selection, expansion strobes or bidirectional CPU data bus.
Internal slot selection remains because onboard slot ROMs still require it.

Slot 7 shares I/O between the canonical IOMEM mailbox at `$C0F1–$C0F3`
and the direct SD master at `$C0F4–$C0FC`, with no mailbox mirrors. Reads
are captured before side effects on the accepted CPU rise edge. The
`sd_spi_*` pins are distinct from the RP2040 `spi_*` pins; see the
[SD controller and ROM contract](../sdcard/spi_sdcard_implementation.md).

## Memory allocation

| Logical backing address | Purpose |
|---|---|
| 000000–00FFFF | MAIN |
| 010000–01FFFF | AUX0 |
| 020000–0FFFFF | AUX1–14 (linear) |
| 100000–10FFFF | AUX15: reserved Apple and slot ROM storage |

MAIN plus AUX0–14 is 1 MiB usable RAM after boot. AUX15 is 64 KiB ROM
backing (writable through AUX selection only during bootstrap). A20 is
required; the generic SDRAM bridge is unchanged.
A23:21 are zero; the bridge still owns physical MAIN/AUX0 interleaving.
C073 captures bits 3:0, upper bits ignored. MAIN always selects bank 0.
RAMRD/RAMWR/ALTZP/80STORE and language card priorities follow the CPLD.
Raw PAGE2 is read back in status, effective video PAGE2 is masked by 80STORE.
DHIRES width follows the old C observer: 80COL and (not HIRES or not AN3).
AppleColor RGB / Video-7 2-bit mode register clocks 80COL on AN3 rising
edges (reset default 11); mode 00 disables DHIRES colour for 560x192 monochrome.
C019 exposes VBLBAR (the inverse of the VGA block's active-high v_blanking).

### Bootstrap compatibility

The single-stage 288-byte FPGA boot ROM overlays reads at $FEE0–$FFFF
using the existing `../p_memory/prom.v` synchronous ROM. HEX byte 0 maps
to $FEE0. The vector table stays at $FFFA–$FFFF, with the reset vector at
$FFFC–$FFFD pointing to $FEE0. Source `boot_rom.asm` derives from the
archived production direct-download receiver. It clears text page 1,
prints the boot prompt, and selects AUX15 before requesting the existing
BOOT_DOWNLOAD command $10. It validates the ACK/status, E013 payload length,
all six headers and END, then installs the six-byte handoff at MAIN $0800.
The handoff writes C046 and jumps through the downloaded reset vector.
No Stage 1 download ($11) is required; the controller protocol is unchanged.

During boot, C073=15 permits ordinary AUX RAM accesses to reserved bank 16,
including ALTZP and language-card write paths. After C046, C073=15 aliases
AUX0 (including a selector left at 15 across handoff), following the prior
CPLD unavailable-bank convention. A final write guard also protects the
ROM backing. Internal Apple and onboard slot ROM reads continue to use bank
16; slot offsets are unchanged. AUX6 is ordinary RAM at all times.
Reset re-enables the boot overlay and ROM loading. The old CPLD boot
firmware, two-stage controller service and all VGA/memory RTL remain intact.

The PROM address is captured at cpu_rise_ce and read data returned one
master clock later; core_done is not asserted until the data is valid.
Override BOOT_ROM_FILE with an absolute or project-relative path when
integrating; the default boot_rom.hex is relative to simulation/build cwd.

Regenerate the image using the bundled `emulators/apple_iie/xa_embedded`
assembler from this directory. The generator builds a small temporary
host adapter with `cc` (or `CC`), without linking the emulator or modifying
XA. An external assembler remains optional via `--xa /path/to/xa`:

```sh
python3 generate_boot_rom.py --check
# omit --check to regenerate boot_rom.hex
```

A directed standalone public-interface test is available with
`bash test_boot_map.sh` (or set `APPLE_VERILATOR` as below). It checks the
PROM latency, all 288 bytes and the lower boundary, vectors, every AUX
bank during boot, language-card writes, post-handoff AUX15 alias,
slot/system ROM reads and reset reopening boot.
It uses a dummy SDRAM response, not the memory subsystem. It does not
execute firmware; full boot acceptance requires real CPU execution.

## Timing changes

All sequential logic is master-clocked. CPU soft switches, language card,
slot ownership and C073 commit at cpu_fall_ce. Address translation is
combinational before the bridge's rising phase capture. Local I/O read data
and mailbox write payload are captured at cpu_rise_ce. SPI retains the
existing synchronized external pins and toggle handshake; CPU publication
uses fall enable. Paddle timing uses 13 CPU cycles per count for both
supported master clocks (96 or 48 master clocks per CPU period).
No physical read-hold tail is needed with split internal data signals.
Unclaimed reads currently return zero, matching the CPLD's simplified local
status convention; authentic floating bus and exact CPU integration are
not claimed. Existing C070/C073 paddle trigger behaviour is retained.

## First build

From this directory:

```sh
unset VERILATOR_BIN
export APPLE_VERILATOR="$HOME/Tools/verilator/bin/verilator"
bash build.sh
bash test_boot_map.sh
```

Do not export VERILATOR_BIN to the Perl wrapper: it is Verilator's own
binary override and can cause recursive launcher processes and OOM. Both
scripts explicitly unset it, use APPLE_VERILATOR as an optional CLI path,
print progress, enforce timeouts, and use one compilation job for the test.
Owner confirmed zero-warning lint and boot_map_tb PASS at both frequencies,
and byte-exact embedded XA assembly. The initial port is accepted.

## Comprehensive verification: Phase 1

See [verification/README.md](verification/README.md) for the standalone MMU
suite, coverage and limitations. From this directory on devel:

```sh
unset VERILATOR_BIN
systemd-run --user --scope -p MemoryMax=2G -p TasksMax=64 \
    bash verification/run_phase1.sh
```

Phase 1: owner confirmed all 14 tests passed at both master clocks on
2026-12-13. Phase 2 adds IOU/soft-switch verification (seven new cases).
Run both phases at both master clocks from this directory:

```sh
unset VERILATOR_BIN
systemd-run --user --scope -p MemoryMax=2G -p TasksMax=64 bash verification/run_phase2.sh
```

Phase 2: owner confirmed 21/21 at both master clocks on 2026-12-13.
Phase 3 adds seven wire-level SPI/IOMEM cases. Run the complete regression:

```sh
unset VERILATOR_BIN
systemd-run --user --scope -p MemoryMax=2G -p TasksMax=64 bash verification/run_phase3.sh
```

Phase 3: owner confirmed 28/28 at both master clocks on 2026-12-13.
Phase 4 adds ten peripheral and paddle-timing scenarios. Run:

```sh
unset VERILATOR_BIN
systemd-run --user --scope -p MemoryMax=2G -p TasksMax=64 bash verification/run_phase4.sh
```

Phase 4: owner confirmed 38/38 at both master clocks on 2026-12-13.
Phase 5 executes the actual single-stage bootstrap with the existing CPU
model and production ROM stream via real SPI pins. Run:

```sh
unset VERILATOR_BIN
systemd-run --user --scope -p MemoryMax=2G -p TasksMax=64 bash verification/run_phase5.sh
```

Phase 5: owner confirmed 44/44 at both master clocks on 2026-12-13.
All five standalone verification phases are accepted (88/88 executions).
The tested source baseline is `dcf1f92e5190a6ac9b738eaefffb27c6bbf73b10`.
Acceptance stops at the downloaded Apple ROM entry; CPU RTL, VGA/SDRAM
integration and OS startup remain later work. Do not modify the independently
verified video subsystem to compensate for system-side defects.

## Phase 6A — standalone DMA acceptance

See [DMA.md](DMA.md) for the approved staged-register ABI and integration
contract. Owner confirmed 52/52 at both master clocks on 2026-12-13.
All eight isolated DMA cases and the original 44 system cases passed.
Tested commit: `98f33cb53dcbf1c78d8e133dfcf6cc26f871381f`.
Phase 6B will add SPI staging/response handling and two localized bus
muxes; actual hardware CPU halt and VGA/SDRAM integration remain pending.

## Phase 6B — SPI and dual bus mux acceptance

Owner confirmed 60/60 at both master clocks on 2026-12-13
(120/120 executions), including all eight new real-SPI integration cases,
eight isolated DMA cases and the original 44 system cases. Tested commit:
`a591698fa2a3d860d165cfdbe70bc703e165b497`.
The two first-run fixes addressed C++ syntax and retained completion flag
assertions only. Production RTL remains unchanged from approved Phase 6B
integration commit 0ea0562. See [DMA.md](DMA.md) and
[verification/README.md](verification/README.md) for scope and results.
Next: Phase 6C integrates apple_system with the independently verified
apple_vga_memory, using real phase enables and cache/SDRAM path, then
qualifies hardware CPU halt/resume. Full FPGA and OS startup remain pending.
