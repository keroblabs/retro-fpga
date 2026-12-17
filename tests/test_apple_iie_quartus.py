#!/usr/bin/env python3
"""Static Phase 7 project preflight; not a substitute for Quartus or STA."""
from pathlib import Path
import re
import subprocess
from verilog_net_check import check_structural_nets

ROOT = Path(__file__).resolve().parents[1]
PROJECT = ROOT / "quartus/cyclonev/apple_iie"
RTL = ROOT / "rtl/apple_fpga/rtl_fpga"
CPU = ROOT / "rtl/apple_fpga/rtl_verilog_dev/65C816"

def check(condition, message):
    if not condition:
        raise AssertionError(message)

def read(path):
    return path.read_text()

qsf = read(PROJECT / "apple_iie.qsf")
top = read(RTL / "board/apple_iie_cyclonev_top.v")
pin_tcl = read(PROJECT / "pin_assignments.tcl")
pairs = re.findall(r"^set_location_assignment PIN_(\w+) -to \{([^}]+)\}$", pin_tcl, re.M)
pins = {name: ball for ball, name in pairs}
check(len(pairs) == len(pins) == len(set(pins.values())), "duplicate pin or signal")

# Independent FPGA-package legality check: the device reference is not the
# schematic or a copy of the QSF. It excludes dedicated VREF/power/JTAG pins.
package_table = ROOT / "docs/hardware/qmtech-cyclone-v/5cefa5f23-io-pins.txt"
package_io = []
for row in package_table.read_text().splitlines():
    if row and not row.startswith("#"):
        bank, balls = row.split(":", 1)
        check(bank in {"3A", "3B", "4A", "5A", "5B", "7A", "8A"}, "unknown package bank")
        package_io.extend(balls.split())
check(len(package_io) == len(set(package_io)) == 240, "incomplete or duplicated F23 package whitelist")
check(set(pins.values()) <= set(package_io),
      f"non-IO package assignment: {sorted(set(pins.values()) - set(package_io))}")
check("R20" not in package_io, "R20 is the dedicated 5A VREF pin, not I/O")
print(f"PASS F23 package legality: {len(pins)} assigned pins in {len(package_io)} I/O whitelist")
standards = re.findall(r'^set_instance_assignment -name IO_STANDARD "3.3-V LVTTL" -to \{([^}]+)\}$', pin_tcl, re.M)
check(set(standards) == set(pins) and len(standards) == len(pins), "I/O standard coverage")

# Every external port bit must be assigned exactly once; no accidental
# pinning of internal debugger observations. Parse the board top's ANSI
# pin declarations (not the second module or instance connection list).
header = top.split(") (", 1)[1].split(");", 1)[0]
ports = {}
for entry in re.split(r",\s*(?=(?:input|output|inout)\b)", header.strip()):
    m = re.fullmatch(r"(input|output|inout)\s+wire\s+(?:\[(\d+):(\d+)\]\s*)?([\w,\s]+)", entry.strip().rstrip(","))
    check(m is not None, f"cannot parse port declaration: {entry}")
    direction, hi, lo, names = m.groups()
    for name in map(str.strip, names.split(",")):
        if hi is None:
            ports[name] = direction
        else:
            for bit in range(int(lo), int(hi)+1):
                ports[f"{name}[{bit}]"] = direction
check(set(ports) == set(pins), f"unassigned or unknown ports: {set(ports)^set(pins)}")

# Directly transcribed from core V02 sheets 2 and 3, not inferred
# from header pin order. Capture the exact data/bank/command ordering.
buses = {
    "SD_data": "AA22 AB22 Y22 Y21 W22 W21 V21 U22 M21 M22 T22 R21 R22 P22 N20 N21 K22 K21 J22 J21 H21 G22 G21 F22 E22 E20 D22 D21 C21 B22 A22 B21",
    "SD_addr": "M18 M20 M16 L17 L19 L18 K16 K17 J18 J19 N19 H18 H20",
    "SD_dqm": "U21 L22 K20 E21",
    "SD_ba": "P19 P18",
}
for bus, balls in buses.items():
    for bit, ball in enumerate(balls.split()):
        name = f"{bus}[{bit}]"
        check(pins[name] == ball, f"{name}: schematic mismatch")
        check(ports[name] == ("inout" if bus == "SD_data" else "output"), f"{name}: incorrect direction")
for name, ball in {
    "CLK_50M": "M9", "KEY1_N": "J17", "SD_cs": "P17", "SD_we": "U20",
    "SD_ras": "P16", "SD_cas": "T19", "SD_cke": "G17", "SD_clk": "G18",
}.items():
    check(pins[name] == ball, f"{name}: direct core net mismatch")

# Independently resolve the daughterboard nets through the owner-confirmed
# U5/J3 and U6/J2 mapping in the hardware reference.
mapping = {}
for row in (ROOT / "docs/hardware/qmtech-cyclone-v/fpga-pin-mapping.md").read_text().splitlines():
    m = re.match(r"\|\s*(\d+)\s*\|\s*(\w+)\s*\|\s*(\w+)\s*\|", row)
    if m:
        number, u5, u6 = m.groups()
        mapping["J3", int(number)] = u5
        mapping["J2", int(number)] = u6
for bus, nums in {
    "VGA_R": [60, 58, 59, 56, 57],
    "VGA_G": [55, 54, 52, 53, 50, 51],
    "VGA_B": [49, 47, 48, 45, 46],
}.items():
    for bit, number in enumerate(nums):
        check(pins[f"{bus}[{bit}]"] == mapping["J3", number], f"{bus}[{bit}]: DB DAC mismatch")
for name, header_name, number in (
    ("VGA_HSYNC_N", "J3", 44), ("VGA_VSYNC_N", "J3", 43),
    ("KEY1_RP2040_N", "J2", 43),
    ("spi_miso", "J2", 42), ("spi_cs", "J2", 41),
    ("spi_clk", "J2", 40), ("spi_mosi", "J2", 39),
    ("CAS_IN", "J2", 60), ("CAS_OUT", "J2", 58),
    ("SPK_OUT", "J2", 57), ("AN0", "J2", 56), ("AN1", "J2", 55),
    ("AN2", "J2", 54), ("AN3", "J2", 53),
    ("PHY_RESET_N", "J3", 26), ("SD_CARD_CLK", "J3", 11),
    ("SD_CARD_DAT0", "J3", 10), ("SD_CARD_CMD", "J3", 12),
    ("SD_CARD_DAT3", "J3", 13),
):
    check(pins[name] == mapping[header_name, number], f"{name}: DB connector mismatch")
board_header = read(ROOT / "rp2040/boards/qmtech_rp2040.h")
check(re.search(r"^#define RETRO_FPGA_RESET_N_PIN 3\b", board_header, re.M),
    "RP2040 reset must be on GPIO3 (J2_IO43)")
check(ports["KEY1_RP2040_N"] == "input" and
    "WEAK_PULL_UP_RESISTOR OFF -to KEY1_RP2040_N" in pin_tcl,
    "RP2040 reset must be input-only and must not oppose the RP2040 pull-down")
check(mapping["J2", 59] not in pins.values(), "JP1 pin 4 must remain free")
for name, direction in {"SD_CARD_DAT0": "input", "SD_CARD_CMD": "output",
                        "SD_CARD_DAT3": "output", "SD_CARD_CLK": "output"}.items():
    check(ports[name] == direction, f"{name}: incorrect SPI direction")
check(all(mapping["J3", n] not in pins.values() for n in (9, 14)), "SD DAT1/2 must remain unassigned")
for port, signal in {"sd_card_detect_n": "1'b0", "sd_spi_miso": "SD_CARD_DAT0",
                     "sd_spi_mosi": "SD_CARD_CMD", "sd_spi_sclk": "SD_CARD_CLK",
                     "sd_spi_cs_n": "SD_CARD_DAT3"}.items():
    check(f".{port}({signal})" in top, f"missing board SD SPI connection: {port}")
print(f"PASS board pin map: {len(pins)} unique explicit pins, complete port coverage")

# QSF explicitly mirrors the hardware CPU test source list, without
# injecting simulation model defines; the only extra source is the board.
assert "set_global_assignment -name DEVICE 5CEFA5F23I7" in qsf
assert "set_parameter -name CLOCK_HZ 50350000" in qsf
assert "set_global_assignment -name TOP_LEVEL_ENTITY apple_iie_cyclonev_top" in qsf
assert 'RESERVE_ALL_UNUSED_PINS "AS INPUT TRI-STATED"' in qsf
assert "source pin_assignments.tcl" in qsf
assert "VERILATOR_RUN" not in qsf and "EXTERNAL_MEMORY" not in qsf
manifest = [(PROJECT / p).resolve() for p in re.findall(r"^set_global_assignment -name VERILOG_FILE (\S+)$", qsf, re.M)]
cmake = read(RTL / "integration_verification/CMakeLists.txt")
core_list = re.search(r"set\(RTL_SOURCES(.*?)\)\nverilate", cmake, re.S).group(1)
cpu_list = re.search(r"set\(CPU_SOURCES(.*?)\)\n    foreach", cmake, re.S).group(1)
expected = {RTL / s for s in re.findall(r"\$\{RTL_ROOT\}/([^\s)]+)", core_list)}
expected |= {CPU / s for s in re.findall(r"\$\{CPU_RTL\}/([^\s\"]+)", cpu_list)}
expected |= {RTL / "apple_fpga_cpu_adapter.v", RTL / "apple_fpga_cpu_top.v", RTL / "board/apple_iie_cyclonev_top.v"}
check(set(manifest) == expected and len(manifest) == len(expected), "manifest differs from verified CPU top")
for source in manifest:
    check(source.is_file(), f"missing source: {source}")
# Quartus treats the VERILOG_FILE manifest as Verilog, not SystemVerilog.
# Guard against known language-mode mistakes; this is a conservative static
# scan, not a full Verilog parser or a substitute for the actual fitter.
sv_construct = re.compile(
    r"\b(?:logic|always_ff|always_comb|always_latch|typedef|struct|enum)\b"
    r"|\b(?:\w+)\s*'\s*\("
    r"|'\s*\{"
    r"|(?<![\w'])'[01xzXZ]\b"
)
for source in manifest:
    # Ignore comments and strings while retaining their line numbers.
    uncommented = re.sub(
        r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"',
        lambda m: re.sub(r"[^\n]", " ", m.group(0)), read(source)
    )
    hit = sv_construct.search(uncommented)
    check(hit is None,
          f"{source.relative_to(ROOT)} contains SystemVerilog-only syntax"
          + (f" at line {uncommented.count(chr(10), 0, hit.start()) + 1}: {hit.group(0)}" if hit else ""))
# The CPU ROM is procedurally initialized; its state index is continuously driven.
microcode = read(CPU / "mcode.v")
check(re.search(r"\breg\s*\[51:0\]\s*M_TAB\s*\[0:2047\]\s*;", microcode),
      "microcode ROM must use a Verilog reg array")
check(re.search(r"\bwire\s*\[3:0\]\s*temp_state\s*;", microcode),
      "continuously assigned microcode index must be a net")
print(f"PASS Verilog manifest language scan: {len(manifest)} sources")
module_count, instance_count = check_structural_nets(manifest)
print(f"PASS structural nets: {module_count} modules, {instance_count} user-module instances")
for rom_name, size in (("BOOT_ROM_FILE", 288), ("CHAR_ROM_FILE", 4096)):
    path = re.search(rf'\.{rom_name}\("([^"]+)"\)', top).group(1)
    values = (PROJECT / path).read_text().split()
    check(len(values) == size and all(0 <= int(v, 16) <= 255 for v in values), f"bad {rom_name}")
for int_name in ("irq_n", "nmi_n", "abort_n"):
    check(f".{int_name}(1'b1)" in top, f"{int_name} must be inactive")
check(".datain_h(1'b1), .datain_l(1'b0)" in top, "SDRAM clock is not same-phase")
check(".CLOCK_HZ(CLOCK_HZ)" in top, "PLL/core frequency contract mismatch")
check("wire board_reset_n = KEY1_N & KEY1_RP2040_N;" in top and
    top.count(".rst(!board_reset_n)") == 2 and ".rst(rst)" in top and
    "wire async_reset_n = board_reset_n & pll_locked;" in top,
    "both reset inputs must reset the PLL and core in each clock profile")
check('roots+=(rtl/apple_fpga/rtl_verilog_dev/65C816)' in read(ROOT / "scripts/build-cyclonev.sh"), "CPU missing from transfer")
print(f"PASS source manifest: {len(manifest)} RTL files, both ROMs and CPU transfer")

# Source the real project QSF through Tcl (mock only the Quartus API).
qsf_mock = r"""
proc set_global_assignment {args} {}
proc set_parameter {args} {set ::parameter $args}
proc set_location_assignment {args} {lappend ::locations $args}
proc set_instance_assignment {args} {}
set locations {}
if {[catch {source apple_iie.qsf} reason]} {puts stderr $reason; exit 1}
if {[llength $locations] != 94 || $parameter ne {-name CLOCK_HZ 50350000}} {exit 1}
puts "PASS QSF Tcl: source pin definitions and default parameter"
"""
subprocess.run(["tclsh"], input=qsf_mock, text=True, cwd=PROJECT, check=True)

# Exercise the SDC in a mock TimeQuest environment. This checks Tcl
# command signatures, clock selection, both profiles and timing equations.
# This remains a mock, not a Quartus netlist or timing sign-off.
mock = r"""
source ../../../rtl/apple_fpga/rtl_fpga/sdram/tests/timequest_constraint_mock.tcl
proc get_ports {names} {return $names}
proc derive_pll_clocks {} {}
# Return clock IDs, not arbitrary query text. Include the forwarded clock
# only after create_generated_clock ran.
proc get_clocks {names} {
    if {$names eq "*"} {return $::clocks}
    set result {}
    foreach id $::clocks {
        if {[dict get $::clock_names $id] in $names} {lappend result $id}
    }
    if {[llength $::forwarded] && "sdram_forwarded" in $names &&
        !$::omit_forwarded} {
        lappend result forwarded
    }
    return $result
}
proc foreach_in_collection {var objects body} {
    uplevel 1 [list foreach $var $objects $body]
}
# Use independent clock IDs, names, periods and physical target collections.
# These names model Quartus's actual Fitter 25.1 fractional PLL hierarchy,
# including escaped dots/tilde and literal square brackets.
proc get_clock_info {opt id} {
    switch -- $opt {
        -name {return [dict get $::clock_names $id]}
        -period {return [dict get $::clock_periods $id]}
        -targets {return [dict get $::clock_targets $id]}
        default {error "unexpected clock query $opt"}
    }
}
proc get_collection_size {objects} {llength $objects}
# Set up the actual reported slow PLL ratio 4125/512, /8. For the fast
# case use the same VCO and /4; the actual fast fit has not yet been run.
proc fixture {profile divide} {
    set cell [format {g_%s\.u_pll|u_ip|general[0].gpll\~} $profile]
    set output [format {%sPLL_OUTPUT_COUNTER|divclk} $cell]
    set vco [format {%sFRACTIONAL_PLL|vcoph[0]} $cell]
    set vco_period [expr {20.0*512/4125}]
    set system_period [expr {$vco_period*$divide}]
    set ::clock_names [dict create ref clk_50m vco $vco out $output \
        other {other_pll|PLL_OUTPUT_COUNTER|divclk} second [format {%sPLL_OUTPUT_COUNTER_COPY|divclk} $cell] \
        duplicate [format {%sx|PLL_OUTPUT_COUNTER|divclk} $cell]]
    set ::clock_periods [dict create ref 20.0 vco $vco_period out $system_period \
        other $system_period second $system_period duplicate $system_period]
    set ::clock_targets [dict create ref REF_PIN vco VCO_PIN out [list $output] \
        other OTHER_PIN second SECOND_PIN duplicate DUPLICATE_PIN]
    set ::clocks {ref vco out}
    set ::omit_forwarded 0
    mock_reset_constraints
}
proc verify {profile divide order} {
    fixture $profile $divide
    set ::clocks $order
    source apple_iie.sdc
    if {[llength $::base_clocks] != 1} {error "unrelated SDRAM base clock"}
    set out_name [dict get $::clock_names out]
    set out_target [dict get $::clock_targets out]
    if {$::forwarded ne [list -name sdram_forwarded -source $out_target -master_clock $out_name -divide_by 1 SD_clk]} {
        error "incorrect forwarded clock: $::forwarded"
    }
    if {$::uncertainty ne {{-add -from {out forwarded} -to {out forwarded} 0.5}} ||
        $::derive_uncertainty_count != 1} {
        error "missing or incorrect additive clock uncertainty: $::uncertainty"
    }
    set dq {SD_data[*]}
    set command {SD_addr[*] SD_ba[*] SD_dqm[*] SD_cs SD_we SD_ras SD_cas SD_cke}
    if {[dict size $::inputs] != 2 ||
        [dict get $::inputs [list -max $dq]] != 10.0 ||
        [dict get $::inputs [list -min $dq]] != 3.0} {
        error "bad input delays"
    }
    if {[dict size $::outputs] != 4} {error "missing or extra output delays"}
    foreach ports [list $command $dq] {
        if {[dict get $::outputs [list -max $ports]] != 3.5 ||
            [dict get $::outputs [list -min $ports]] != -2.8} {
            error "bad output delays: $ports"
        }
    }
    if {$::cuts ne {{-from {spi_cs spi_clk spi_mosi CAS_IN KEY1_N KEY1_RP2040_N}}}} {error "unexpected cut path"}
    set outputs {VGA_R[*] VGA_G[*] VGA_B[*] VGA_HSYNC_N VGA_VSYNC_N spi_miso CAS_OUT SPK_OUT AN0 AN1 AN2 AN3}
        if {$::max_delays ne [list [list -to $outputs [dict get $::clock_periods out]] \
            {-to {SD_CARD_CLK SD_CARD_CMD SD_CARD_DAT3} 10.0} {-from SD_CARD_DAT0 8.0}]} {
        error "missing or incorrect peripheral max-delay constraint"
    }
}
proc reject {expected} {
    if {![catch {source apple_iie.sdc} reason] || [string first $expected $reason] < 0} {
        error "expected '$expected' rejection, got '$reason'"
    }
}
verify slow 8 {ref vco out}
verify slow 8 {out other vco ref second}
verify fast 4 {ref vco out}
verify fast 4 {vco out other ref}
fixture slow 8
dict set ::clock_periods out 16.0
reject "Unsupported achieved master period"
fixture slow 8
set ::clocks {ref vco other second}
reject "Expected one Apple PLL divided output clock, found 0"
fixture slow 8
set ::clocks {ref vco out duplicate}
reject "Expected one Apple PLL divided output clock, found 2"
fixture slow 8
dict set ::clock_targets out {}
reject "Expected exactly one physical PLL output"
fixture fast 4
dict set ::clock_targets out {OUT_PIN OTHER_PIN}
reject "Expected exactly one physical PLL output"
fixture slow 8
set ::omit_forwarded 1
reject "Expected both system and forwarded SDRAM clocks for uncertainty"
puts "PASS board SDC: both PLL profiles, strict TimeQuest command forms, clock pairs, rejection cases and SDRAM delay equations"
"""
# tclsh stdin can return success after an error, so wrap in catch/exit.
script = "if {[catch {\n" + mock + "\n} reason]} {puts stderr $reason; exit 1}\n"
subprocess.run(["tclsh"], input=script, text=True, cwd=PROJECT, check=True)
subprocess.run(["tclsh", str(RTL / "sdram/tests/sdram_timing_test.tcl")], check=True)
