"""Run the standalone probe with mock SWD register/SRAM reads (no hardware)."""

import hashlib
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


TEMPLATE = Path(__file__).resolve().parents[1] / "tools" / "keyboard_probe.cfg"
sys.path.insert(0, str(TEMPLATE.parent))
from prepare_keyboard_probe import write_tray_bundle


class TrayBundleTests(unittest.TestCase):
    def test_bundle_contains_exact_elf_probe_and_loader(self):
        firmware = b"synthetic SRAM image"
        config = "synthetic probe\n"
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "tray"
            write_tray_bundle(path, firmware, config)
            self.assertEqual((path / "rp2040-keyboard.elf").read_bytes(), firmware)
            self.assertEqual((path / "keyboard-probe.cfg").read_text(), config)
            original = TEMPLATE.parents[2] / "scripts" / "program-rp2040.sh"
            self.assertEqual((path / original.name).read_bytes(), original.read_bytes())
            entries = (path / "SHA256SUMS").read_text().splitlines()
            self.assertEqual(len(entries), 3)
            for entry in entries:
                checksum, name = entry.split("  ", 1)
                self.assertEqual(hashlib.sha256((path / name).read_bytes()).hexdigest(), checksum)
            with self.assertRaisesRegex(ValueError, "choose a fresh one"):
                write_tray_bundle(path, b"other image", config)
            self.assertEqual((path / "rp2040-keyboard.elf").read_bytes(), firmware)


@unittest.skipUnless(shutil.which("tclsh"), "tclsh not installed")
class KeyboardProbeTests(unittest.TestCase):
    def run_probe(self, wrong_image=False, boot_only=False, pad_level=1, pad_disabled=False):
        # Undefined commands (such as reset, halt, and writes) fail in the
        # mock. RX FIFO data reads are also absent from the allowable map.
        mock = r"""
rename source source_file
proc find {name} {return $name}
proc source {name} {}
proc adapter {args} {}
proc gdb_port {arg} {}
proc telnet_port {arg} {}
proc tcl_port {arg} {}
proc init {} {}
proc targets {target} {if {$target ne "rp2040.core0"} {error "wrong SWD core"}}
proc echo {text} {puts $text}
proc sleep {ms} {
    global later
    set expected [expr {[info exists ::probe_boot_only] ? 1000 : 10000}]
    if {$ms != $expected} {error "wrong snapshot interval: $ms"}
    set later 1
}
proc shutdown {} {}
proc read_memory {addr width count} {
    global later wrong pad_level pad_disabled
    if {[info exists ::probe_boot_only] && $addr >= 0x40014090 &&
        $addr != 0x4001c010} {error "unexpected keyboard read in boot mode"}
    switch -- "$addr,$width,$count" {
        0x20000000,32,2 {return [list 0x00a8fade [expr {$wrong ? 0 : 0x55}]]}
        0x20000010,32,1 {return 0x03fe43b2}
        0x20000014,32,1 {return [expr {$later ? 5 : 2}]}
        0x20000018,32,1 {return [expr {$later ? 4 : 1}]}
        0x40014018,32,1 {return [expr {0x2200 | ($pad_level << 17)}]}
        0x4001401c,32,1 {return 5}
        0x4001c010,32,1 {return [expr {0x40 | ($pad_disabled << 7)}]}
        0x40014090,32,1 {return 0x000a0000}
        0x40014094,32,1 {return 5}
        0x400140f8,32,1 {return 0x00000c00}
        0x4001c04c,32,1 {return 0x40}
        0x50200000,32,1 {return 1}
        0x50200008,32,1 {return 0}
        0x5020000c,32,1 {return 0}
        0x502000c8,32,1 {return 0x0196e700}
        0x502000cc,32,1 {return 0x1201fc00}
        0x502000d4,32,1 {return 25}
        0x502000dc,32,1 {return 0x00090000}
        default {error "unexpected read $addr $width $count"}
    }
}
set later 0
set probe_sha256 example
set probe_code {{main 0x20000002 {0xa8 0x00 0x55}}}
set probe_fields {{stage 0x20000013 8} {input 0x20000014 32} {delivered 0x20000018 32}}
        """
        mock += f"\nset wrong {int(wrong_image)}\nset pad_level {pad_level}\nset pad_disabled {int(pad_disabled)}\n"
        if boot_only:
            mock += "set probe_boot_only 1\n"
        mock += f'if {{[catch {{source_file {{{TEMPLATE}}}}} err]}} {{puts stderr $err; exit 1}}\n'
        return subprocess.run(["tclsh"], input=mock, text=True, capture_output=True, check=False)

    def test_reads_before_and_after_without_touching_fifo(self):
        result = self.run_probe()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("SRAM code samples matched the probe ELF", result.stdout)
        self.assertIn("BEFORE firmware: stage=3 input=2 delivered=1", result.stdout)
        self.assertIn("AFTER firmware: stage=3 input=5 delivered=4", result.stdout)
        self.assertIn("pad_level=1 peripheral_level=1 output_enabled=0 input_enabled=1 mux=5", result.stdout)
        self.assertIn("enabled=1 in_pin=18 jmp_pin=18 clkdiv=0x0196e700 pc=25 wrap_bottom=24", result.stdout)

    def test_boot_probe_reports_reset_output_and_observed_level_separately(self):
        for pad_level, pad_disabled in ((1, False), (0, False), (0, True)):
            with self.subTest(pad_level=pad_level, pad_disabled=pad_disabled):
                result = self.run_probe(boot_only=True, pad_level=pad_level, pad_disabled=pad_disabled)
                self.assertEqual(result.returncode, 0, result.stderr)
                for label in ("BEFORE", "AFTER"):
                    self.assertIn(f"{label} firmware:", result.stdout)
                    self.assertIn(f"{label} GPIO3 reset: pad_level={pad_level} drive_level=1 "
                                  f"output_enabled={int(not pad_disabled)} input_enabled=1 mux=5", result.stdout)
                self.assertNotIn("PIO0", result.stdout)
                self.assertNotIn("press the A key", result.stdout)

    def test_refuses_to_interpret_sram_with_wrong_image(self):
        result = self.run_probe(wrong_image=True, boot_only=True)
        self.assertEqual(result.returncode, 1)
        self.assertIn("SRAM code does not match the probe ELF", result.stderr)
        self.assertIn("main at 0x20000004: expected 0x55, read 0x00", result.stderr)
        self.assertNotIn("BEFORE firmware", result.stdout)
        self.assertNotIn("AFTER firmware", result.stdout)
        self.assertNotIn("GPIO3 reset", result.stdout)


if __name__ == "__main__":
    unittest.main()