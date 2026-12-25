# Apple IIe: replace an SD-card hard drive (S7/D1 or S7/D2)

For an **already prepared** QMTECH Cyclone V SD card. This procedure replaces
one ProDOS volume without repartitioning or formatting the card. For initial
card preparation, see [sdcard-fedora.md](../rtl/apple_fpga/rtl_fpga/sdcard/sdcard-fedora.md).
The [slot 7 SD ROM](../rtl/apple_fpga/rtl_fpga/sdcard/hdd_src_sdcard.asm)
defines the fixed drive offsets.

## 1. Layout

Partition 1 (MBR type `0xDA`) begins at physical LBA 2048 and is exactly
64 MiB. It holds two raw 32 MiB slots. Partition 2 (FAT32) is unrelated.

| Drive | Offset within partition 1 (512-byte sectors) | Physical card LBA | Maximum ProDOS blocks |
| --- | ---: | ---: | ---: |
| S7/D1 (boot drive) | 0 | 2048 | 65535 |
| S7/D2 | 65536 | 67584 | 65535 |

The last sector of each slot is padding. Do not write it. A full ProDOS
volume has 65,535 blocks (33,553,920 bytes, 32 MiB minus 512 bytes).
The original `count=16384` command writes only 8 MiB. The SD ROM reports
the volume size from root directory block 2, not from the slot capacity.

## 2. Prepare the image

Use a raw ProDOS block-order image, not a 2MG container, DOS-order disk,
archive or filesystem partition. Preserve the original. From the repo root:

```bash
python3 scripts/resize-prodos.py GEOS.po GEOS-large.po
```

With no explicit output filename the script creates `GEOS-resized.po`.
The default is 65535 blocks; to choose another size, e.g. 32768:

```bash
python3 scripts/resize-prodos.py small.po small-16MiB.po --blocks 32768
```

The script expands the volume header and allocation bitmap, relocating the
bitmap if necessary; it preserves existing allocated file blocks and the boot
blocks. It refuses shrinking, existing output files and unsupported layouts.
Trimmed images are supported if the complete allocation bitmap is present and
every omitted block is marked free. For example, a GEOS image of 1,966
physical blocks declaring a 65,535-block volume can be restored by zero-padding
to its declared size without modifying any existing bytes, including the
header and bitmap. If any omitted block is allocated, the script refuses to
proceed. Growth beyond the declared volume still updates the filesystem.

It assumes the source filesystem is healthy; it is not a full ProDOS checker
and cannot independently verify GEOS-specific hidden data.
If GEOS is a 2MG or floppy image, first check that it is a compatible
bootable ProDOS volume; growing a disk does not install or configure GEOS.

## 3. Identify the existing card and back it up

Power off the Apple IIe before removing the card. In Fedora:

```bash
lsblk -p -o NAME,SIZE,TYPE,MODEL,SERIAL,TRAN,FSTYPE,MOUNTPOINTS
```

Identify the actual SD card by model/size; **do not assume /dev/sda is the
SD card**. Replace these example paths; a built-in reader may use
`/dev/mmcblk0` and `/dev/mmcblk0p1`.

```bash
DEV=/dev/sdX
P1=/dev/sdX1
sudo sfdisk --dump "$DEV"
lsblk -p "$DEV"
sudo blockdev --getss "$DEV"
sudo blockdev --getsize64 "$P1"
```

Confirm an MBR/DOS partition table, 512-byte sectors, first partition
`start=2048, size=131072, type=da`, and size 67108864 bytes. Verify P1
belongs to DEV. Unmount **all** mounted partitions on this card and release
any swap, LVM, RAID or encrypted mappings before proceeding. Check again
with `lsblk`. Do not format either partition.

Save the whole raw partition to a new backup file on the host (not the SD
card). Choose an unused filename; `conv=excl` prevents overwriting an old
backup:

```bash
sudo dd if="$P1" of=apple-hdd-partition-backup.bin \
    bs=512 count=131072 iflag=fullblock conv=excl,fsync status=progress
```

Verify the backup is exactly 67108864 bytes and the command succeeds.

## 4. Write one drive

These commands are for a verified **65535-block** raw image created above.
Check the image size first: `stat -c %s GEOS-large.po` must print 33553920.
Confirm P1 and the target drive, since its existing contents will be replaced.
Run **only the command for the drive you intend to replace**.

### S7/D1 (boot GEOS)

```bash
sudo dd if=GEOS-large.po of="$P1" \
    bs=512 seek=0 count=65535 \
    iflag=fullblock conv=notrunc,fsync status=progress &&
sudo cmp --bytes=33553920 --ignore-initial=0:0 GEOS-large.po "$P1"
```

### S7/D2 (keep the D1 boot volume)

```bash
sudo dd if=GEOS-large.po of="$P1" \
    bs=512 seek=65536 count=65535 \
    iflag=fullblock conv=notrunc,fsync status=progress &&
sudo cmp --bytes=33553920 --ignore-initial=0:33554432 GEOS-large.po "$P1"
```

`seek` is relative to the partition, not the entire card. Never use
`$DEV` or partition 2 as the destination. For smaller unpadded images, use
the [validated write_prodos procedure](../rtl/apple_fpga/rtl_fpga/sdcard/sdcard-fedora.md#2-write-and-verify-the-raw-prodos-images)
with offset 0 or 65536; use the actual header block count, not 65535.
A successful `cmp` is silent. Stop if either command fails.
If replacing D2, boot still starts from D1; use ProDOS to access D2.

## 5. Test on the Apple IIe

Run `sync`, safely remove the card, insert it into the powered-off FPGA
board, and power up. Confirm the expected volume names and free block counts
in ProDOS or Copy II Plus. Try a file read/write on the enlarged volume and
verify the other drive remains intact. Then try GEOS and the mouse.
