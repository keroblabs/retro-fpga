#!/usr/bin/env python3
"""Grow a raw ProDOS block-order volume without modifying its source image."""

import argparse
from pathlib import Path
import struct
import sys

BLOCK_SIZE = 512
BITS_PER_BITMAP_BLOCK = BLOCK_SIZE * 8
MAX_BLOCKS = 65535
ROOT = 2 * BLOCK_SIZE
BITMAP_PTR = ROOT + 0x27
TOTAL_BLOCKS = ROOT + 0x29


def bitmap_blocks(blocks):
    return (blocks + BITS_PER_BITMAP_BLOCK - 1) // BITS_PER_BITMAP_BLOCK


def u16(data, offset):
    return struct.unpack_from("<H", data, offset)[0]


def resize(data, target):
    """Return (resized image, original block count, old/new bitmap pointers).

    Assumes a healthy ProDOS volume; validates basic geometry and the root
    directory/bitmap allocation, but is not a full filesystem checker.
    """
    if not 3 <= target <= MAX_BLOCKS:
        raise ValueError("target must be between 3 and 65535 blocks")
    if data[:4] == b"2IMG":
        raise ValueError("2MG container detected; extract raw ProDOS blocks first")
    if len(data) % BLOCK_SIZE or not 3 <= len(data) // BLOCK_SIZE <= 65536:
        raise ValueError("input must be a raw image of 3 to 65536 complete blocks")
    if (data[ROOT + 4] >> 4 != 0xF or
            not 1 <= (data[ROOT + 4] & 0xF) <= 15 or
            data[ROOT + 0x23] != 0x27 or data[ROOT + 0x24] != 13):
        raise ValueError("invalid ProDOS volume directory header")

    old = u16(data, TOTAL_BLOCKS)
    old_ptr = u16(data, BITMAP_PTR)
    old_map_size = bitmap_blocks(old)
    actual = len(data) // BLOCK_SIZE
    if not 3 <= old <= MAX_BLOCKS:
        raise ValueError("invalid declared volume size")
    if target < old:
        raise ValueError("shrinking a ProDOS volume is not supported")
    if old_ptr < 3 or old_ptr + old_map_size > old:
        raise ValueError("allocation bitmap is outside the volume")

    if old_ptr + old_map_size > actual:
        raise ValueError("truncated input: allocation bitmap is incomplete")

    old_map = data[old_ptr * BLOCK_SIZE:(old_ptr + old_map_size) * BLOCK_SIZE]

    def was_free(block):
        return bool(old_map[block // 8] & (0x80 >> (block % 8)))

    # A trimmed image is safe to zero-extend only if every omitted block
    # is marked free. A missing allocated block is not recoverable by padding.
    if actual < old:
        for block in range(actual, old):
            if not was_free(block):
                raise ValueError(f"truncated input: allocated block {block} is missing")

    # Refuse obvious inconsistencies rather than overwriting directory blocks.
    reserved = {0, 1, *range(old_ptr, old_ptr + old_map_size)}
    previous, block = 0, 2
    while block:
        if not 2 <= block < min(old, actual) or block in reserved:
            raise ValueError("invalid or cyclic root directory chain")
        reserved.add(block)
        offset = block * BLOCK_SIZE
        if u16(data, offset) != previous:
            raise ValueError("invalid root directory back link")
        previous, block = block, u16(data, offset + 2)
    if any(was_free(block) for block in reserved):
        raise ValueError("boot, root directory or bitmap block marked free")

    if target == old:
        return data[:old * BLOCK_SIZE].ljust(old * BLOCK_SIZE, b"\x00"), old, old_ptr, old_ptr

    new_map_size = bitmap_blocks(target)

    def available(block):
        return (block >= old or old_ptr <= block < old_ptr + old_map_size
                or was_free(block))

    def fits(start):
        return (start >= 3 and start + new_map_size <= target and
                all(available(b) for b in range(start, start + new_map_size)))

    # Keep the existing bitmap if expansion does not collide with live data.
    # Otherwise prefer extending into fresh space, then search for a free run.
    if fits(old_ptr):
        new_ptr = old_ptr
    elif fits(old):
        new_ptr = old
    else:
        run = 0
        for block in range(3, target):
            run = run + 1 if available(block) else 0
            if run == new_map_size:
                new_ptr = block - run + 1
                break
        else:
            raise ValueError("no contiguous free space for the enlarged bitmap")

    # Preserve all existing allocation bits, release the old bitmap if moved,
    # mark added capacity free and reserve every block of the new bitmap.
    # A zero-initialized bitmap also keeps all out-of-volume bits unavailable.
    new_map = bytearray(new_map_size * BLOCK_SIZE)
    for block in range(target):
        if (available(block) and
                not new_ptr <= block < new_ptr + new_map_size):
            new_map[block // 8] |= 0x80 >> (block % 8)

    result = bytearray(data[:old * BLOCK_SIZE])
    result.extend(bytes(target * BLOCK_SIZE - len(result)))
    start = new_ptr * BLOCK_SIZE
    result[start:start + len(new_map)] = new_map
    struct.pack_into("<H", result, BITMAP_PTR, new_ptr)
    struct.pack_into("<H", result, TOTAL_BLOCKS, target)
    return result, old, old_ptr, new_ptr


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path, help="source raw .po/.bin image")
    parser.add_argument("output", type=Path, nargs="?",
                        help="new image (default: IMAGE-resized.EXT)")
    parser.add_argument("--blocks", type=int, default=MAX_BLOCKS,
                        help="target block count (default: %(default)s)")
    args = parser.parse_args()
    source = args.image
    output = args.output or source.with_name(source.stem + "-resized" + source.suffix)
    try:
        if not source.is_file():
            raise ValueError("source must be a regular file")
        if source.stat().st_size > 65536 * BLOCK_SIZE:
            raise ValueError("input exceeds the raw ProDOS image size limit")
        data = source.read_bytes()
        result, old, old_ptr, new_ptr = resize(data, args.blocks)
        # Exclusive creation protects the input and any existing output.
        with output.open("xb") as handle:
            try:
                handle.write(result)
            except BaseException:
                handle.close()
                output.unlink()
                raise
    except (OSError, ValueError) as error:
        parser.exit(1, f"error: {error}\n")
    if len(data) // BLOCK_SIZE < old:
        print(f"Restored {old - len(data) // BLOCK_SIZE:,} omitted free blocks")
    print(f"{source}: {old} -> {args.blocks} blocks ({len(result):,} bytes)")
    print(f"Allocation bitmap: block {old_ptr} -> {new_ptr}")
    print(f"Output: {output}")


if __name__ == "__main__":
    main()
