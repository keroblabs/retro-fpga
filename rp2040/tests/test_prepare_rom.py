import json
import re
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import prepare_rom as rom


class PrepareRomTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.output = self.root / "generated"

    def cli(self, *args, ok=True, out=None):
        result = subprocess.run([sys.executable, "-B", rom.__file__, "--out-dir",
                                 str(out or self.output), *map(str, args)],
                                capture_output=True, text=True, check=False)
        if ok:
            self.assertEqual(result.returncode, 0, result.stderr)
        else:
            self.assertNotEqual(result.returncode, 0, result.stdout)
        return result

    def test_project_image_and_reproducibility(self):
        self.cli()
        self.cli("--check")
        second = self.root / "second"
        self.cli(out=second)
        files = {f.name: f.read_bytes() for f in self.output.iterdir()}
        self.assertEqual(files, {f.name: f.read_bytes() for f in second.iterdir()})
        self.assertEqual(set(files), set(rom.ARTIFACTS))
        apple, backing, payload = (files[name] for name in rom.ARTIFACTS[:3])
        manifest = json.loads(files[rom.MANIFEST])
        self.assertEqual(manifest["profile"], "basic-no-slots")
        self.assertEqual(manifest["absent_slots"], [1, 2, 4, 5, 6, 7])
        self.assertEqual(manifest["fill_byte"], 0)
        for name, info in manifest["binaries"].items():
            self.assertEqual(info, dict(size=len(files[name]), sha256=rom.sha256(files[name])))
        self.assertEqual(rom.sha256(apple), rom.APPLE_SHA256)
        self.assertEqual(apple[0x7FFC:0x7FFE], bytes.fromhex("62fa"))
        self.assertEqual(backing, bytes(0x8000) + apple + bytes(0x10000))
        self.assertEqual(len(payload), 57363)
        self.assertEqual(manifest["payload_crc32"], f"{zlib.crc32(payload):08x}")
        values = re.findall(rb"0x([a-f0-9]{2}),", files["boot-download-v1.c"])
        self.assertEqual(bytes(int(value, 16) for value in values), payload)
        self.cli("--apple-bin", self.output / "apple-system.bin", out=second)
        self.assertEqual((second / "boot-download-v1.bin").read_bytes(), payload)

    def test_synthetic_layout(self):
        # Distinguish each page and both ends of each record independently
        # of the generator's record table.
        apple = bytearray((i // 256 + i % 256) % 256 for i in range(32768))
        apple[0x7FFC:0x7FFE] = bytes.fromhex("62fa")
        slots = {1: b"one", 2: b"two", 4: b"four", 5: b"five", 6: b"six", 7: b"seven"}
        backing, payload, _ = rom.pack_image(apple, slots)
        self.assertEqual(len(backing), 131072)
        self.assertEqual(backing[0x3000:0x4000], bytes(4096))
        for slot, data in slots.items():
            self.assertEqual(backing[slot * 4096:(slot + 1) * 4096], data.ljust(4096, b"\x00"))
        offsets = (0, 0x1003, 0x2006, 0x6009, 0xA00C, 0xB00F, 0xE012)
        headers = (b"\1\x10\x10", b"\1\x20\x10", b"\1\x40\x40", b"\1\x80\x40",
                   b"\11\xd0\x10", b"\1\xd0\x30")
        for i, (start, header) in enumerate(zip(offsets, headers)):
            self.assertEqual(payload[start:start + 3], header)
            src = (0x1000, 0x2000, 0x4000, 0x8000, 0xC000, 0xD000)[i]
            end = offsets[i + 1]
            self.assertEqual(payload[start + 3:end], backing[src:src + end - start - 3])
        self.assertEqual(payload[-5:-3], bytes.fromhex("62fa"))
        self.assertEqual(payload[offsets[-1]:], b"\0")

    def test_strict_header_and_hash(self):
        header = rom.DEFAULT_HEADER.read_text(encoding="utf-8")
        self.assertEqual(rom.parse_apple_header("char other[] = {0xFF};\n" + header),
                         rom.load_apple(rom.DEFAULT_HEADER, False))
        self.assertEqual(rom.parse_apple_header(header.replace("0xa0,", "0240/*ok*/,", 1)),
                         rom.load_apple(rom.DEFAULT_HEADER, False))
        for corrupt in (header.replace("apple_rom_bin", "other"), header + header,
                        header.replace("0xa0,", "0x100,", 1), header.replace("0xa0,", ",", 1),
                        header.replace("0xa0,", "123u,", 1), header.replace("0xa0,", "-1,", 1),
                        header.replace("0xa0,", "", 1), header.replace("0xa0,", "0/* */xa0,", 1),
                        header.replace("0xa0,", '"anything",', 1)):
            with self.assertRaises(ValueError):
                rom.parse_apple_header(corrupt)
        changed = self.root / "different.h"
        changed.write_text(header.replace("0xa0,", "0xa1,", 1), encoding="utf-8")
        self.assertIn("fingerprint", self.cli("--apple-header", changed, ok=False).stderr)
        wrong_size = self.root / "short.bin"
        wrong_size.write_bytes(bytes(99))
        self.cli("--apple-bin", wrong_size, ok=False)
        wrong_size.write_bytes(bytes(32768))
        self.assertIn("vector", self.cli("--apple-bin", wrong_size, ok=False).stderr)

    def test_binary_slots_are_opt_in_and_checked(self):
        data = bytes.fromhex("a500ff5a")
        slot = self.root / "empty-slot-test.bin"
        slot.write_bytes(data)
        self.cli("--slot", f"7={slot}", ok=False)
        self.cli("--profile", "with-slots", "--slot", f"7={slot}")
        self.assertEqual((self.output / "rom-backing.bin").read_bytes()[0x7000:0x8000],
                         data.ljust(4096, b"\0"))
        for spec in (f"0={slot}", f"3={slot}", f"8={slot}", f"12={slot}", "2=", "1=missing.bin"):
            self.cli("--profile", "with-slots", "--slot", spec, ok=False)
        self.cli("--profile", "with-slots", "--slot", f"2={slot}", "--slot", f"2={slot}", ok=False)
        for size in (0, 4097):
            slot.write_bytes(bytes(size))
            self.cli("--profile", "with-slots", "--slot", f"2={slot}", ok=False)

    def test_check_does_not_publish_and_failed_regeneration_invalidates(self):
        self.cli()
        payload = self.output / "boot-download-v1.bin"
        original = payload.read_bytes()
        for broken in (original[:-1], b"\0" + original[1:]):
            payload.write_bytes(broken)
            self.cli("--check", ok=False)
            self.assertEqual(payload.read_bytes(), broken)
        self.cli("--apple-header", self.root / "missing.h", ok=False)
        self.assertEqual(list(self.output.iterdir()), [])
        self.cli()
        self.cli("--profile", "unknown", ok=False)
        self.assertEqual(list(self.output.iterdir()), [])


if __name__ == "__main__":
    unittest.main()