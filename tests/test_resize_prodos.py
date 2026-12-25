"""Host-only regression tests for the ProDOS image grower."""
import importlib.util
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "resize-prodos.py"
SPEC = importlib.util.spec_from_file_location("resize_prodos", SCRIPT)
resize_prodos = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(resize_prodos)


def make_volume(blocks, allocated=(), bitmap=6, all_used=False):
    data = bytearray(blocks * 512)
    for block in range(2, 6):
        struct.pack_into("<HH", data, block * 512,
                         block - 1 if block > 2 else 0,
                         block + 1 if block < 5 else 0)
    data[1028:1033] = b"\xf4TEST"
    data[1024 + 0x23:1024 + 0x25] = bytes([39, 13])
    struct.pack_into("<HH", data, 1024 + 0x27, bitmap, blocks)
    used = set(range(6)) | set(range(bitmap, bitmap + (blocks + 4095) // 4096))
    used.update(allocated)
    for block in allocated:
        data[block * 512:(block + 1) * 512] = b"X" * 512
    if not all_used:
        for block in range(blocks):
            if block not in used:
                data[bitmap * 512 + block // 8] |= 0x80 >> (block % 8)
    return data


def is_free(data, block):
    bitmap = struct.unpack_from("<H", data, 1024 + 0x27)[0]
    return bool(data[bitmap * 512 + block // 8] & (0x80 >> (block % 8)))


class ResizeTests(unittest.TestCase):
    def test_default_size_and_bitmap_relocation(self):
        source = make_volume(16384, allocated=[10, 19, 100, 16383])
        before = bytes(source)
        result, old, old_ptr, new_ptr = resize_prodos.resize(source, 65535)
        self.assertEqual((old, old_ptr, new_ptr), (16384, 6, 16384))
        self.assertEqual(len(result), 33553920)
        self.assertEqual(struct.unpack_from("<H", result, 1024 + 0x29)[0], 65535)
        self.assertEqual(source, before)
        self.assertEqual(result[:1024], source[:1024])
        self.assertEqual(result[3 * 512:6 * 512], source[3 * 512:6 * 512])
        for block in [10, 19, 100, 16383]:
            self.assertFalse(is_free(result, block))
            self.assertEqual(result[block * 512:(block + 1) * 512], b"X" * 512)
        for block in range(65535):
            expected = (block not in {0, 1, 2, 3, 4, 5, 10, 19, 100, 16383}
                        and not 16384 <= block < 16400)
            self.assertEqual(is_free(result, block), expected, block)
        self.assertFalse(is_free(result, 65535))  # padding bit

    def test_in_place_bitmap_growth_and_partial_block(self):
        source = make_volume(280, allocated=[22])
        result, _, _, ptr = resize_prodos.resize(source, 4097)
        self.assertEqual(ptr, 6)
        self.assertFalse(is_free(result, 6))
        self.assertFalse(is_free(result, 7))
        self.assertTrue(is_free(result, 4096))
        self.assertFalse(is_free(result, 4097))
        self.assertFalse(is_free(result, 22))

    def test_relocate_to_older_free_space_when_growth_is_small(self):
        source = make_volume(4096, allocated=[7, 4095])
        result, _, _, ptr = resize_prodos.resize(source, 4097)
        self.assertEqual(ptr, 8)
        self.assertTrue(is_free(result, 6))
        self.assertFalse(is_free(result, 8))
        self.assertFalse(is_free(result, 9))

    def test_no_space_rejected(self):
        source = make_volume(4096, all_used=True)
        with self.assertRaisesRegex(ValueError, "contiguous"):
            resize_prodos.resize(source, 4097)

    def test_invalid_input_and_shrinking(self):
        source = make_volume(280)
        for image, target in [(source, 279), (source, 65536),
                              (source[:-1], 1000), (b"2IMG" + source[4:], 1000)]:
            with self.subTest(target=target), self.assertRaises(ValueError):
                resize_prodos.resize(image, target)
        source[6 * 512] |= 0x80  # boot block incorrectly marked free
        with self.assertRaisesRegex(ValueError, "marked free"):
            resize_prodos.resize(source, 1000)

    def test_cli_default_output_and_no_overwrite(self):
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "disk.po"
            original = make_volume(280, allocated=[25])
            source.write_bytes(original)
            command = [sys.executable, str(SCRIPT), str(source)]
            subprocess.run(command, check=True, capture_output=True)
            output = source.with_name("disk-resized.po")
            self.assertEqual(output.stat().st_size, 33553920)
            self.assertEqual(source.read_bytes(), original)
            result = subprocess.run(command, capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(output.stat().st_size, 33553920)

    def test_trimmed_geos_geometry(self):
        full = make_volume(65535, allocated=[1965])
        trimmed = full[:1966 * 512]
        result, old, old_ptr, new_ptr = resize_prodos.resize(trimmed, 65535)
        self.assertEqual((old, old_ptr, new_ptr), (65535, 6, 6))
        self.assertEqual(len(result), 33553920)
        self.assertEqual(result, full)

    def test_trimmed_volume_can_also_grow(self):
        full = make_volume(16384, allocated=[10, 100])
        trimmed = full[:101 * 512]
        padded_result = resize_prodos.resize(full, 65535)
        self.assertEqual(resize_prodos.resize(trimmed, 65535), padded_result)

    def test_trimmed_image_with_missing_allocated_block_rejected(self):
        full = make_volume(65535, allocated=[1966])
        with self.assertRaisesRegex(ValueError, "allocated block 1966 is missing"):
            resize_prodos.resize(full[:1966 * 512], 65535)

    def test_truncated_bitmap_rejected(self):
        full = make_volume(65535)
        with self.assertRaisesRegex(ValueError, "bitmap is incomplete"):
            resize_prodos.resize(full[:21 * 512], 65535)

    def test_trimmed_directory_block_marked_free_rejected(self):
        full = make_volume(65535)
        struct.pack_into("<H", full, 5 * 512 + 2, 1966)
        with self.assertRaisesRegex(ValueError, "root directory chain"):
            resize_prodos.resize(full[:1966 * 512], 65535)

    def test_noop_preserves_image(self):
        source = make_volume(280)
        result, _, _, _ = resize_prodos.resize(source, 280)
        self.assertEqual(result, source)


if __name__ == "__main__":
    unittest.main()
