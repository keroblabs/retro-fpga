#!/usr/bin/env python3
"""Create an empty, non-bootable raw ProDOS block-order disk image."""

import argparse
from pathlib import Path
import re
import struct

BLOCK_SIZE = 512
BITS_PER_BITMAP_BLOCK = BLOCK_SIZE * 8
MIN_BLOCKS = 16
MAX_BLOCKS = 65535
ROOT_START = 2
BITMAP_START = 6


def bitmap_blocks(blocks):
    return (blocks + BITS_PER_BITMAP_BLOCK - 1) // BITS_PER_BITMAP_BLOCK


def format_volume(blocks, name="UNTITLED"):
    """Return a new zero-filled image with an initialized ProDOS filesystem."""
    if not MIN_BLOCKS <= blocks <= MAX_BLOCKS:
        raise ValueError(f"block count must be between {MIN_BLOCKS} and {MAX_BLOCKS}")
    if not re.fullmatch(r"[A-Za-z][A-Za-z0-9.]{0,14}", name):
        raise ValueError("volume name must be 1-15 ASCII letters, digits or dots, starting with a letter")
    name = name.upper().encode("ascii")

    data = bytearray(blocks * BLOCK_SIZE)

    # Blocks 0 and 1 are reserved for boot loaders, but contain no boot code.
    # Four linked root directory blocks provide 51 empty file entries.
    for block in range(ROOT_START, BITMAP_START):
        prev_block = block - 1 if block > ROOT_START else 0
        next_block = block + 1 if block < BITMAP_START - 1 else 0
        struct.pack_into("<HH", data, block * BLOCK_SIZE, prev_block, next_block)

    # ProDOS 8 Technical Reference, Appendix B.2.2.
    root = ROOT_START * BLOCK_SIZE
    data[root + 4] = 0xF0 | len(name)
    data[root + 5:root + 5 + len(name)] = name
    # Reserved bytes, creation date/time (unspecified), version, minimum
    # version and file count remain zero. Access = read/write/rename/destroy.
    data[root + 0x22:root + 0x25] = bytes([0xC3, 0x27, 13])
    struct.pack_into("<HH", data, root + 0x27, BITMAP_START, blocks)

    # One MSB-first bit per logical block: 1 = free, 0 = allocated.
    # Leave boot, root, bitmap and out-of-volume bits clear.
    first_free = BITMAP_START + bitmap_blocks(blocks)
    bitmap = BITMAP_START * BLOCK_SIZE
    for block in range(first_free, blocks):
        data[bitmap + block // 8] |= 0x80 >> (block % 8)
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="new raw .po or .bin image (must not exist)")
    parser.add_argument("--blocks", type=int, required=True,
                        help=f"volume size in 512-byte blocks ({MIN_BLOCKS}-{MAX_BLOCKS})")
    parser.add_argument("--name", default="UNTITLED", help="ProDOS volume name (default: %(default)s)")
    args = parser.parse_args()
    try:
        data = format_volume(args.blocks, args.name)
        # Exclusive creation protects existing images and physical devices.
        handle = args.output.open("xb")
        try:
            with handle:
                handle.write(data)
        except BaseException:
            args.output.unlink()
            raise
    except (OSError, ValueError) as error:
        parser.exit(1, f"error: {error}\n")

    used = BITMAP_START + bitmap_blocks(args.blocks)
    print(f"Created /{args.name.upper()}: {args.blocks:,} blocks ({len(data):,} bytes)")
    print(f"Used: {used:,} blocks; free: {args.blocks - used:,} blocks")
    print(f"Output: {args.output}")


if __name__ == "__main__":
    main()
