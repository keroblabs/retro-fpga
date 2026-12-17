#!/usr/bin/env python3
"""Prepare a read-only keyboard probe or a matching Tray SRAM bundle."""

import argparse
import hashlib
import re
import subprocess
import sys
import tempfile
from pathlib import Path


FIELDS = (
    ("stage", "diag.stage"), ("fault", "diag.fault"),
    ("downloaded", "diag.boot_bytes_consumed"), ("frames", "diag.frames"),
    ("invalid_frames", "diag.invalid_frames"), ("selector", "diag.last_selector"),
    ("flags", "diag.last_flags"), ("input", "keyboard.input"),
    ("errors", "keyboard.errors"), ("overruns", "keyboard.overruns"),
    ("suppressed", "keyboard.suppressed"), ("unsupported", "keyboard.unsupported"),
    ("dropped", "keyboard.dropped"), ("queued", "keyboard.count"),
    ("in_flight", "keyboard.in_flight"), ("delivered", "keyboard.delivered"),
)
CODE_SAMPLES = ("main", "board_init", "board_uart_read")
SAMPLE_SIZE = 32


def get_layout(gdb, elf):
    # GDB is used only as a local ELF/DWARF reader on devel. No target is attached.
    command = [gdb, "-nx", "--batch", "-iex", "set auto-load off", "-se", str(elf)]
    command += ["-ex", 'printf "PIO %u\\n", (unsigned)sizeof(keyboard_rx_program_instructions)']
    for label, field in FIELDS:
        value = f"rp2040_firmware.{field}"
        command += ["-ex", f'printf "PROBE {label} 0x%x %u\\n", '
                    f"(unsigned)&{value}, (unsigned)sizeof({value})"]
    for symbol in CODE_SAMPLES:
        address = f"((unsigned){symbol} & ~1u)"
        args = ", ".join(f"(unsigned)*(unsigned char *)({address} + {i})"
                         for i in range(SAMPLE_SIZE))
        fmt = "0x%02x " * SAMPLE_SIZE
        command += ["-ex", f'printf "CODE {symbol} 0x%x {fmt}\\n", {address}, {args}']

    result = subprocess.run(command, capture_output=True, text=True, check=False)
    if not re.search(r"^PIO [1-9][0-9]*$", result.stdout, re.M):
        raise ValueError(f"keyboard RX PIO program not found; use the unstripped keyboard-enabled ELF\n{result.stderr}")
    fields = re.findall(r"^PROBE (\w+) (0x[0-9a-f]+) (1|2|4)$", result.stdout, re.M)
    code = re.findall(r"^CODE (\w+) (0x[0-9a-f]+) ((?:0x[0-9a-f]{2} )+)$", result.stdout, re.M)
    if (result.returncode or [label for label, _, _ in fields] != [label for label, _ in FIELDS]
            or tuple(label for label, _, _ in code) != CODE_SAMPLES):
        raise ValueError(f"cannot resolve probe symbols; use the exact unstripped SRAM ELF\n{result.stderr}")
    for _, address, size in fields:
        start, length = int(address, 16), int(size)
        if start % length or not 0x20000000 <= start <= 0x20042000 - length:
            raise ValueError(f"diagnostic field is not aligned SRAM: {address}")
    for _, address, data in code:
        if len(data.split()) != SAMPLE_SIZE or not 0x20000000 <= int(address, 16) <= 0x20042000 - SAMPLE_SIZE:
            raise ValueError(f"code sample is outside SRAM: {address}")
    return fields, code


def probe_config(digest, fields, code):
    template = Path(__file__).with_name("keyboard_probe.cfg").read_text(encoding="utf-8")
    prefix = f"# Generated from SRAM ELF SHA-256 {digest}\nset probe_sha256 {digest}\n"
    prefix += "set probe_fields {\n" + "".join(
        f"    {{{label} {address} {int(size) * 8}}}\n" for label, address, size in fields) + "}\n"
    prefix += "set probe_code {\n" + "".join(
        f"    {{{label} {address} {{{data.strip()}}}}}\n" for label, address, data in code) + "}\n\n"
    return prefix + template


def write_tray_bundle(path, firmware, config):
    if path.exists():
        raise ValueError(f"bundle directory already exists; choose a fresh one: {path}")
    loader = Path(__file__).resolve().parents[2] / "scripts" / "program-rp2040.sh"
    files = {
        "rp2040-keyboard.elf": firmware,
        "keyboard-probe.cfg": config.encode("utf-8"),
        "program-rp2040.sh": loader.read_bytes(),
    }
    checksums = "".join(f"{hashlib.sha256(data).hexdigest()}  {name}\n" for name, data in files.items())
    with tempfile.TemporaryDirectory(prefix=".keyboard-probe-", dir=path.parent) as temp:
        staging = Path(temp) / "bundle"
        staging.mkdir()
        for name, data in files.items():
            (staging / name).write_bytes(data)
        (staging / "SHA256SUMS").write_text(checksums, encoding="ascii")
        staging.rename(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path, help="unstripped keyboard-enabled SRAM ELF")
    parser.add_argument("--gdb", default="arm-none-eabi-gdb", help="local Arm GDB executable")
    output = parser.add_mutually_exclusive_group(required=True)
    output.add_argument("--out", type=Path, help="standalone OpenOCD configuration")
    output.add_argument("--tray-dir", type=Path, help="fresh directory for the ELF, probe, loader and checksums")
    args = parser.parse_args()
    try:
        if args.out and args.out.resolve() == args.elf.resolve():
            raise ValueError("probe output must not overwrite the ELF")
        firmware = args.elf.read_bytes()
        fields, code = get_layout(args.gdb, args.elf)
        if args.elf.read_bytes() != firmware:
            raise ValueError("ELF changed during probe generation; wait for the build to finish")
        digest = hashlib.sha256(firmware).hexdigest()
        config = probe_config(digest, fields, code)
        if args.tray_dir:
            write_tray_bundle(args.tray_dir, firmware, config)
        else:
            args.out.write_text(config, encoding="utf-8")
    except (OSError, ValueError) as err:
        parser.exit(1, f"prepare_keyboard_probe: {err}\n")
    print(f"Keyboard probe generated for {digest}: {args.tray_dir or args.out}")


if __name__ == "__main__":
    main()