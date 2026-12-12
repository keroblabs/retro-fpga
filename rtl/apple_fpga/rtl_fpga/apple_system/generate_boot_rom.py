#!/usr/bin/env python3
"""Assemble the FPGA-only 256-byte boot ROM without changing CPLD artifacts."""
import argparse
import os
import shlex
from pathlib import Path
import subprocess
import tempfile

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
