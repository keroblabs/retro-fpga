#!/usr/bin/env python3
"""Assemble the FPGA-only boot ROM without changing CPLD artifacts."""
import argparse
import os
import shlex
import struct
from pathlib import Path
import subprocess
import tempfile

ROM_START = 0xFEE0
ROM_END = 0xFFFF
ROM_SIZE = ROM_END - ROM_START + 1
VECTORS_START = 0xFFFA

root = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--xa", help="Optional external XA executable (default: bundled embedded XA)")
parser.add_argument("--check", action="store_true")
args = parser.parse_args()
with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / "boot.bin"
    if args.xa:
        subprocess.run([args.xa, "-o", str(binary), str(root / "boot_rom.asm")],
                       check=True)
    else:
        repo = root.parents[3]
        xa = repo / "emulators/apple_iie/xa_embedded"
        exe = Path(tmp) / "xa_host"
        sources = ["xa.c", "xaa.c", "xacharset.c", "xal.c", "xao.c",
                   "xap.c", "xar.c", "xar2.c", "xat.c", "xau.c"]
        subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
            "-std=gnu11", "-O2", "-I", str(xa),
            "-I", str(repo / "host_common/system"),
            str(root / "xa_host.c"), *[str(xa / s) for s in sources],
            "-o", str(exe)
        ], check=True)
        subprocess.run([str(exe), str(root / "boot_rom.asm"), str(binary)],
                       check=True, cwd=root)
    data = binary.read_bytes()
if len(data) != ROM_SIZE:
    raise SystemExit(f"Expected {ROM_SIZE} bytes for ${ROM_START:04X}-${ROM_END:04X}, got {len(data)}")
nmi, reset, irq = struct.unpack_from("<HHH", data, VECTORS_START - ROM_START)
if reset != ROM_START:
    raise SystemExit(f"Expected reset vector ${ROM_START:04X}, got ${reset:04X}")
if not all(ROM_START <= vector < VECTORS_START for vector in (nmi, irq)):
    raise SystemExit("NMI and IRQ vectors must point inside the boot ROM before the vector table")
if data.count(bytes([0xA9, 0x0F, 0x8D, 0x73, 0xC0])) != 1:
    raise SystemExit("Expected exactly one AUX15 selection")
out = "".join(f"{b:02x}\n" for b in data)
path = root / "boot_rom.hex"
if args.check:
    if path.read_text() != out:
        raise SystemExit("boot_rom.hex is stale")
else:
    path.write_text(out)
print(f"PASS FPGA boot ROM: {ROM_SIZE} bytes, reset vector {reset:04X}, AUX15")
