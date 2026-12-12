#!/usr/bin/env python3
"""Assemble the FPGA-only 256-byte boot ROM without changing CPLD artifacts."""
import argparse
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--xa", default="xa")
parser.add_argument("--check", action="store_true")
args = parser.parse_args()
with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / "boot.bin"
    subprocess.run([args.xa, "-o", str(binary), str(root / "boot_rom.asm")],
                   check=True)
    data = binary.read_bytes()
if len(data) != 256 or data[252:254] != bytes([0, 255]):
    raise SystemExit("Expected 256 bytes with reset vector FF00")
if data.count(bytes([0xA9, 0x0F, 0x8D, 0x73, 0xC0])) != 1:
    raise SystemExit("Expected exactly one AUX15 selection")
out = "".join(f"{b:02x}\n" for b in data)
path = root / "boot_rom.hex"
if args.check:
    if path.read_text() != out:
        raise SystemExit("boot_rom.hex is stale")
else:
    path.write_text(out)
print("PASS FPGA boot ROM: 256 bytes, reset vector FF00, AUX15")
