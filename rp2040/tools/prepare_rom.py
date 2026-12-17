#!/usr/bin/env python3
"""Prepare immutable BOOT_DOWNLOAD v1 assets. No ROM fetching or assembly."""

import argparse
import hashlib
import json
import re
import sys
import tempfile
import zlib
from pathlib import Path


DEFAULT_HEADER = (Path(__file__).resolve().parents[2] /
                  "emulators/apple_iie/emulator/onboard/apple2rom.h")
APPLE_SIZE = 0x8000
APPLE_SHA256 = "c17bc38c75ba96c33a30c688a1efd60144811073423533fe7f8453cdd9457aab"
RESET_VECTOR = 0xFA62
BACKING_SIZE = 0x20000
SLOT_SIZE = 0x1000
SLOTS = (1, 2, 4, 5, 6, 7)
PAYLOAD_SIZE = 0xE013
# Source offset, record type, destination high byte, page count.
RECORDS = ((0x1000, 0x01, 0x10, 0x10), (0x2000, 0x01, 0x20, 0x10),
           (0x4000, 0x01, 0x40, 0x40), (0x8000, 0x01, 0x80, 0x40),
           (0xC000, 0x09, 0xD0, 0x10), (0xD000, 0x01, 0xD0, 0x30))
MANIFEST = "rom-manifest.json"
ARTIFACTS = ("apple-system.bin", "rom-backing.bin", "boot-download-v1.bin",
             "boot-download-v1.h", "boot-download-v1.c", MANIFEST)

LITERAL = r"(?:0[xX][0-9a-fA-F]+|0[0-7]*|[1-9][0-9]*)"
ARRAY = re.compile(r"\bapple_rom_bin\s*\[\s*(" + LITERAL + r")?\s*\]\s*=\s*\{([^{}]*)\}\s*;")
ARRAY_ASSIGNMENT = re.compile(r"\bapple_rom_bin\s*\[[^\[\]]*\]\s*=")


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def int_literal(token):
    if not re.fullmatch(LITERAL, token):
        raise ValueError(f"expected an integer literal, got {token[:40]!r}")
    if token[:2].lower() == "0x":
        return int(token, 16)
    return int(token, 8 if token.startswith("0") else 10)


def parse_apple_header(text):
    # Replace comments with whitespace, never glue adjacent tokens together.
    text = re.sub(r"/\*.*?\*/|//[^\n]*|\"(?:\\.|[^\"\\])*\"|'(?:\\.|[^'\\])*'",
                  lambda match: " " if match[0].startswith("/") else "?", text, flags=re.DOTALL)
    matches = list(ARRAY.finditer(text))
    if len(matches) != 1 or len(ARRAY_ASSIGNMENT.findall(text)) != 1:
        raise ValueError("expected exactly one apple_rom_bin array initializer")
    declared_size, initializer = matches[0].groups()
    tokens = initializer.split(",")
    if not tokens[-1].strip():
        tokens.pop()
    if len(tokens) != APPLE_SIZE or (declared_size and int_literal(declared_size) != APPLE_SIZE):
        raise ValueError(f"apple_rom_bin must have exactly {APPLE_SIZE} literal bytes")
    values = [int_literal(token.strip()) for token in tokens]
    if any(v > 255 for v in values):
        raise ValueError("non-byte constant in apple_rom_bin")
    return bytes(values)


def reset_vector(apple):
    return int.from_bytes(apple[0x7FFC:0x7FFE], "little")


def load_apple(path, raw):
    # Read at most one byte beyond the intended size for binary inputs.
    if raw:
        with path.open("rb") as f:
            apple = f.read(APPLE_SIZE + 1)
    else:
        apple = parse_apple_header(path.read_text(encoding="utf-8"))
    if len(apple) != APPLE_SIZE:
        raise ValueError(f"Apple ROM must be exactly {APPLE_SIZE} bytes")
    if reset_vector(apple) != RESET_VECTOR:
        raise ValueError(f"unexpected Apple reset vector: ${reset_vector(apple):04X}")
    if sha256(apple) != APPLE_SHA256:
        raise ValueError("Apple ROM fingerprint differs from the accepted project ROM")
    return apple


def load_slots(assignments):
    slots = {}
    for assignment in assignments:
        spec, sep, filename = assignment.partition("=")
        if not sep or not re.fullmatch(r"[0-9]", spec) or not filename or int(spec) not in SLOTS:
            raise ValueError(f"invalid slot assignment {assignment!r}; use SLOT=BIN, slot 1, 2, 4–7")
        slot = int(spec)
        if slot in slots:
            raise ValueError(f"duplicate slot {slot}")
        with Path(filename).open("rb") as f:
            data = f.read(SLOT_SIZE + 1)
        if not 0 < len(data) <= SLOT_SIZE:
            raise ValueError(f"slot {slot} must contain 1–{SLOT_SIZE} bytes")
        slots[slot] = data
    return slots


def pack_image(apple, slots):
    if len(apple) != APPLE_SIZE or reset_vector(apple) != RESET_VECTOR:
        raise ValueError("wrong Apple system ROM length or reset vector")
    backing = bytearray(BACKING_SIZE)
    backing[0x8000:0x10000] = apple
    for slot, data in slots.items():
        if slot not in SLOTS or not 0 < len(data) <= SLOT_SIZE:
            raise ValueError(f"invalid slot {slot} or size")
        start = slot * SLOT_SIZE
        backing[start:start + len(data)] = data

    payload = bytearray()
    records = []
    for source, kind, dest_high, pages in RECORDS:
        size = pages * 256
        records.append(dict(header_offset=len(payload), header=[kind, dest_high, pages],
                            backing_offset=source, cpu_destination=dest_high * 256,
                            size=size, language_card_bank=1 if kind == 9 else 2))
        payload += bytes((kind, dest_high, pages)) + backing[source:source + size]
    payload.append(0)
    if len(payload) != PAYLOAD_SIZE:
        raise ValueError("incorrect BOOT_DOWNLOAD payload length")
    return bytes(backing), bytes(payload), records


def make_artifacts(apple, slots, profile, source_name, source_format):
    backing, payload, records = pack_image(apple, slots)
    crc32 = zlib.crc32(payload)
    apple_hash = sha256(apple)
    files = dict(zip(ARTIFACTS[:3], (apple, backing, payload)))
    manifest = {
        "profile": profile,
        "version": 1,
        "apple_source": dict(name=source_name, format=source_format, size=len(apple),
                             sha256=apple_hash, backing_offset=0x8000, reset_vector=RESET_VECTOR),
        "slots": {str(slot): dict(size=len(data), backing_offset=slot * SLOT_SIZE,
                                  sha256=sha256(data)) for slot, data in sorted(slots.items())},
        "absent_slots": [slot for slot in SLOTS if slot not in slots],
        "reserved_slots": [0, 3],
        "fill_byte": 0,
        "records": records,
        "end_offset": len(payload) - 1,
        "payload_size": len(payload),
        "payload_crc32": f"{crc32:08x}",
        "binaries": {name: dict(size=len(data), sha256=sha256(data)) for name, data in files.items()},
    }
    files[MANIFEST] = (json.dumps(manifest, indent=2, sort_keys=True) + "\n").encode("utf-8")
    files["boot-download-v1.h"] = f"""/* Generated by prepare_rom.py; do not edit. */
#ifndef RETRO_BOOT_DOWNLOAD_V1_H
#define RETRO_BOOT_DOWNLOAD_V1_H
#include <stdint.h>
#define BOOT_DOWNLOAD_V1_LENGTH {len(payload)}u
#define BOOT_DOWNLOAD_V1_CRC32 UINT32_C(0x{crc32:08x})
#define BOOT_DOWNLOAD_V1_SOURCE_ID UINT32_C(0x{apple_hash[:8]})
#ifdef __cplusplus
extern "C" {{
#endif
extern const uint8_t boot_download_v1[];
#ifdef __cplusplus
}}
#endif
#endif
""".encode("ascii")
    lines = ["    " + "".join(f"0x{b:02x}," for b in payload[i:i + 16])
             for i in range(0, len(payload), 16)]
    files["boot-download-v1.c"] = ("/* Generated by prepare_rom.py; do not edit. */\n"
                                  "#include \"boot-download-v1.h\"\n"
                                  "const uint8_t boot_download_v1[] = {\n" + "\n".join(lines) +
                                  "\n};\n_Static_assert(sizeof boot_download_v1 == BOOT_DOWNLOAD_V1_LENGTH,"
                                  " \"BOOT_DOWNLOAD v1 payload length\");\n").encode("ascii")
    return files


def publish(out_dir, files):
    out_dir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".rom-stage-", dir=out_dir) as temp:
        staging = Path(temp)
        for name in ARTIFACTS:
            (staging / name).write_bytes(files[name])
        for name in ARTIFACTS:
            if (staging / name).read_bytes() != files[name]:
                raise ValueError(f"failed to validate staged artifact: {name}")
        # CMake requires the manifest as an output. It is the commit marker:
        # an interrupted replacement cannot count as a successful generation.
        for name in ARTIFACTS:
            (staging / name).replace(out_dir / name)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--apple-header", type=Path)
    source.add_argument("--apple-bin", type=Path)
    parser.add_argument("--profile", default="basic-no-slots",
                        help="basic-no-slots (default) or with-slots (allow binary slot inputs)")
    parser.add_argument("--slot", action="append", default=[], metavar="SLOT=BIN")
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--check", action="store_true", help="compare every artifact without writing")
    args = parser.parse_args(argv)
    try:
        if not args.check:
            (args.out_dir / MANIFEST).unlink(missing_ok=True)
        if args.profile not in ("basic-no-slots", "with-slots"):
            raise ValueError(f"invalid ROM profile {args.profile!r}")
        if args.profile == "basic-no-slots" and args.slot:
            raise ValueError("slot inputs are not permitted in basic-no-slots")
        path = args.apple_bin or args.apple_header or DEFAULT_HEADER
        raw = args.apple_bin is not None
        files = make_artifacts(load_apple(path, raw), load_slots(args.slot), args.profile,
                               path.name, "raw" if raw else "c-header")
        if args.check:
            for name in ARTIFACTS:
                if (args.out_dir / name).read_bytes() != files[name]:
                    raise ValueError(f"artifact mismatch: {name}")
        else:
            publish(args.out_dir, files)
    except (OSError, ValueError) as err:
        if not args.check:
            for name in ARTIFACTS:
                try:
                    (args.out_dir / name).unlink(missing_ok=True)
                except OSError:
                    pass  # Preserve the original diagnostic and fail the build.
        print(f"prepare_rom: {err}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())