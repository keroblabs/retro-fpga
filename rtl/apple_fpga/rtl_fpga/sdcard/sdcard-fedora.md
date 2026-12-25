# Prepare the QMTECH ProDOS microSD on Fedora

**This repartitions the selected card and destroys its existing layout.** Back up
the card first. Use a disposable SDHC card for bring-up. Do not run the commands
on a system disk, and do not continue after a failed device or geometry check.

Use an MBR (DOS) partition table and a reader that exposes **512-byte logical
sectors**. Partition 1 is **raw ProDOS image space, not FAT**: two 32 MiB slots
take all 64 MiB, and the FPGA driver reads fixed sector addresses rather than
FAT files. Only partition 2 is FAT32. Do not create a filesystem on partition 1.

| Area | Card LBA (512 bytes) | Size / use |
| --- | ---: | --- |
| MBR | 0 | Partition table; the drive ROM checks the first entry and signature |
| Partition 1 | 2048–133119 | 64 MiB, MBR type `0xDA` (non-filesystem data) |
| S7,D1 | 2048–67582 | Up to 65,535 ProDOS blocks; put the bootable image here |
| D1 padding | 67583 | One sector, not written |
| S7,D2 | 67584–133118 | Up to 65,535 ProDOS blocks |
| D2 padding | 133119 | One sector, not written |
| Partition 2 | 133120 to end of card | MBR type `0x0C` (FAT32 LBA), unused by the FPGA driver |

Each maximum-size ProDOS image is 33,553,920 bytes (32 MiB minus 512 bytes).
The two write offsets **relative to partition 1** are 0 and 65,536 sectors.
The firmware rejects logical block `$FFFF` on both drives, and the following
Linux copy also skips that sector even for an input padded to 32 MiB.

## 1. Select and repartition the card

In a Bash terminal:

```bash
sudo dnf install util-linux dosfstools coreutils diffutils
lsblk -p -o NAME,SIZE,TYPE,MODEL,SERIAL,TRAN,RM,FSTYPE,MOUNTPOINTS
```

Unplug and reinsert the reader if needed to identify the correct whole-disk
node by size and model. Replace `/dev/sdX` below. A built-in reader may use
`/dev/mmcblkN` instead. **Unmount every mounted partition on this card** with
`sudo umount <partition>` and check `lsblk` again. Stop if any child is in use
as swap, LVM, RAID, or an encrypted mapping. If the desktop automounts volumes,
unmount them again before formatting or copying.

```bash
DEV=/dev/sdX     # replace with the verified whole card, not a partition
DEV=$(readlink -f -- "$DEV")

card_idle() {
    local mounts types type
    mounts=$(lsblk -nrpo MOUNTPOINTS "$DEV") || return 1
    [[ "$mounts" != *[![:space:]]* ]] || return 1
    types=$(lsblk -nro TYPE "$DEV") || return 1
    while IFS= read -r type; do
        [[ "$type" == disk || "$type" == part ]] || return 1
    done <<< "$types"
}

partition_sd() {
    [[ -b "$DEV" && $(lsblk -dnro TYPE "$DEV") == disk ]] || return 1
    [[ $(sudo blockdev --getss "$DEV") == 512 ]] || return 1
    card_idle || { echo 'Unmount and release the card before writing' >&2; return 1; }
    lsblk -p -o NAME,SIZE,TYPE,MODEL,SERIAL,FSTYPE,MOUNTPOINTS "$DEV" || return 1
    local confirm
    read -r -p "Type the exact card path ($DEV) to ERASE its partition table: " confirm
    [[ "$confirm" == "$DEV" ]] || return 1
    sudo sfdisk --lock=yes --wipe always --wipe-partitions never "$DEV" <<'PARTITIONS'
label: dos
unit: sectors

start=2048, size=131072, type=da
start=133120, type=c
PARTITIONS
}

partition_sd && sudo udevadm settle && sudo sfdisk --dump "$DEV" && lsblk -p "$DEV"
```

Confirm that the dump shows both start LBAs and types from the table above,
and that partition 1 has exactly 131,072 sectors. If the new partition nodes
did not appear, reinsert the card, identify it again, and verify the table
before continuing. Replace both paths below with the partition nodes shown by
`lsblk` (for example `/dev/mmcblk0p1` and `/dev/mmcblk0p2`). Keep them unmounted.

```bash
P1=/dev/sdX1
P2=/dev/sdX2

check_geometry() {
    [[ -b "$P1" && -b "$P2" &&
       $(lsblk -dnro PKNAME "$P1") == "${DEV##*/}" &&
       $(lsblk -dnro PKNAME "$P2") == "${DEV##*/}" &&
       $(lsblk -dnro START "$P1") == 2048 &&
       $(lsblk -dnro START "$P2") == 133120 &&
    $(sudo blockdev --getsize64 "$P1") == 67108864 ]] && card_idle
}

check_geometry && sudo mkfs.fat -F 32 -n RETRODATA "$P2" && sudo fsck.fat -n "$P2"
```

## 2. Write and verify the raw ProDOS images

For replacing just one drive on an existing card, see the [SD hard-drive workflow](../../../../docs/sd-card-hdd-workflow.md), including the ProDOS image enlargement utility.

Use raw 512-byte **ProDOS block order** images, not 2MG, ZIP, or DOS-ordered
sector dumps. Drive 1 needs a bootable image with ProDOS and its startup files;
drive 2 can be a blank formatted ProDOS volume. Give the two volumes distinct
names. A smaller, valid volume is allowed; its actual size comes from its root
directory header. There is no padding or conversion step. The repository's
[example boot disk](../../../../emulators/apple_iie/images/harddrive/hdd_01.bin)
is 8 MiB and can be used for the first boot.

```bash
write_prodos() {
    local image=$1 offset=$2 bytes kind lo hi blocks
    check_geometry || { echo 'Wrong target partition geometry' >&2; return 1; }
    [[ "$offset" == 0 || "$offset" == 65536 ]] || return 1
    [[ -f "$image" ]] || { echo "Missing image: $image" >&2; return 1; }
    bytes=$(stat -c %s -- "$image") || return 1
    (( bytes >= 1536 && bytes <= 33554432 && bytes % 512 == 0 )) || {
        echo 'Image must contain 3 to 65536 complete raw sectors' >&2; return 1;
    }
    kind=$(od -An -j $((2*512+4)) -N1 -tu1 -- "$image") || return 1
    read -r lo hi <<< "$(od -An -j $((2*512+0x29)) -N2 -tu1 -- "$image")"
    blocks=$((lo + 256*hi))
    (( (kind >> 4) == 15 && blocks >= 3 && blocks <= 65535 && blocks <= bytes/512 )) || {
        echo 'Invalid ProDOS volume header or truncated image' >&2; return 1;
    }
    sudo dd if="$image" of="$P1" bs=512 seek="$offset" count="$blocks" \
        iflag=fullblock conv=notrunc,fsync status=progress || return 1
    sudo cmp --bytes="$((blocks*512))" --ignore-initial="0:$((offset*512))" -- "$image" "$P1"
}

IMG1=/path/to/bootable.po
IMG2=/path/to/data-volume.po
write_prodos "$IMG1" 0 && write_prodos "$IMG2" 65536 && sync
```

`cmp` is silent on a match; do not proceed after a difference. The copies
touch only the declared ProDOS volume sizes, not the alignment sectors or the
FAT32 volume. Never use the whole card or partition 2 as the `dd` destination.
After syncing, unmount any auto-mounted volumes and safely remove the card.

## 3. Boot the FPGA from drive 1

Insert the prepared card **before** resetting or powering up the QMTECH board.
Use the [matching Cyclone V build](../../../../quartus/cyclonev/apple_iie/README.md)
and a [slot-ROM-enabled RP2040 build](../../../../rp2040/README.md#direct-sd-boot).
The RP2040 still downloads the Apple and slot ROMs at reset; the FPGA SD master
then reads the ProDOS boot sector from S7,D1. It does not send disk data over
the RP2040 link. The card-detect contact is not wired, so missing cards are
reported by command failures/timeouts, not a reliable presence bit. Do not
hot-swap during a transfer. Review the [SD implementation](spi_sdcard_implementation.md)
and verify the first board boot with disposable media before using a working card.

On the VGA display, confirm that the boot image reaches its ProDOS startup
screen. Verify that both S7,D1 and S7,D2 report their expected volume names.
For the first write test, use disposable media and copy a file to drive 2,
then read it back. If startup fails, capture the J9 SPI pins: look for 80
startup clocks with CS high, then the initialization sequence and a CMD17
read of S7,D1. Do not assume the RP2040 is serving the disk.