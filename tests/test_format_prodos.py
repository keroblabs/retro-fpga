"""Host-only regression tests for empty ProDOS disk creation."""

import importlib.util
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

SCRIPTS = Path(__file__).resolve().parents[1] / "scripts"
SCRIPT = SCRIPTS / "format-prodos.py"


def load_script(name):
    spec = importlib.util.spec_from_file_location(name, SCRIPTS / (name + ".py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


formatter = load_script("format-prodos")
resizer = load_script("resize-prodos")


def u16(data, offset):
    return struct.unpack_from("<H", data, offset)[0]


class FormatTests(unittest.TestCase):
    def test_512_kib_header(self):
        image = formatter.format_volume(1024, "Multiscribe")
        self.assertEqual(len(image), 524288)
        self.assertEqual(image[:1024], bytes(1024))
        self.assertEqual(image[1028:1044], b"\xfbMULTISCRIBE" + bytes(4))
        self.assertEqual(image[1044:1056], bytes(12))
        self.assertEqual(image[1056:1063], bytes([0, 0, 0xC3, 39, 13, 0, 0]))
        self.assertEqual(u16(image, 1063), 6)
        self.assertEqual(u16(image, 1065), 1024)
        self.assertEqual(image[1067:1536], bytes(469))
        for block, links in [(2, (0, 3)), (3, (2, 4)), (4, (3, 5)), (5, (4, 0))]:
            start = block * 512
            self.assertEqual(struct.unpack_from("<HH", image, start), links)
            if block != 2:
                self.assertEqual(image[start + 4:start + 512], bytes(508))
        self.assertEqual(image[3072:3584], b"\x01" + b"\xff" * 127 + bytes(384))
        self.assertEqual(image[3584:], bytes(1017 * 512))

    def test_bitmap_geometry_and_padding(self):
        for blocks, reserved in [(16, 7), (280, 7), (1024, 7),
                                 (4096, 7), (4097, 8), (65535, 22)]:
            with self.subTest(blocks=blocks):
                image = formatter.format_volume(blocks)
                self.assertEqual(len(image), blocks * 512)
                self.assertEqual(u16(image, 1065), blocks)
                bitmap = image[3072:reserved * 512]
                for block in range(len(bitmap) * 8):
                    free = bool(bitmap[block // 8] & (128 >> (block % 8)))
                    self.assertEqual(free, reserved <= block < blocks, block)

    def test_valid_and_invalid_names(self):
        image = formatter.format_volume(16, "a1234567890123.")
        self.assertEqual(image[1028:1044], b"\xffA1234567890123.")
        for bad in ["", "1DISK", "HAS SPACE", "A/B", "A_B", "A\n", "Aé", "A" * 16]:
            with self.subTest(name=bad), self.assertRaises(ValueError):
                formatter.format_volume(16, bad)

    def test_invalid_sizes(self):
        for blocks in [-1, 0, 15, 65536]:
            with self.subTest(blocks=blocks), self.assertRaises(ValueError):
                formatter.format_volume(blocks)

    def test_existing_resizer_accepts_formatted_image(self):
        source = formatter.format_volume(1024, "TEST")
        unchanged, old, old_ptr, new_ptr = resizer.resize(source, 1024)
        self.assertEqual((old, old_ptr, new_ptr), (1024, 6, 6))
        self.assertEqual(unchanged, source)
        grown, _, _, _ = resizer.resize(source, 4097)
        self.assertEqual(grown, formatter.format_volume(4097, "TEST"))

    def test_cli_and_refusal_to_overwrite(self):
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / "disk.po"
            cmd = [sys.executable, str(SCRIPT), str(output), "--blocks", "1024",
                   "--name", "multiscribe"]
            result = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("1,017 blocks", result.stdout)
            original = output.read_bytes()
            self.assertEqual(original, formatter.format_volume(1024, "MULTISCRIBE"))
            result = subprocess.run(cmd, capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(output.read_bytes(), original)

    def test_cli_invalid_input_creates_no_image(self):
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / "disk.po"
            result = subprocess.run([sys.executable, str(SCRIPT), str(output),
                                     "--blocks", "65536"], capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
