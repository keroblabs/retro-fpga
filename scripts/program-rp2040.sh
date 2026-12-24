#!/usr/bin/env bash
# Tray-only volatile RP2040 loader. No flash programming path.
set -Eeuo pipefail
if [[ $# != 2 || "$1" != --sram ]]; then
    echo "Usage: $0 --sram LOCAL_ELF (optional RP2040_FTDI_PORT environment variable)" >&2
    exit 2
fi
command -v openocd >/dev/null
command -v python3 >/dev/null
# USB device addresses change on reconnect; identify the FT232H by port path.
# Keep the selector in this script so it can still be copied to Tray standalone.
select_ftdi_port() {
    local requested=${1:-} setting=$2 path port
    local -a matches=()
    for path in /sys/bus/usb/devices/*; do
        [[ -r "$path/idVendor" && -r "$path/idProduct" ]] || continue
        [[ $(<"$path/idVendor") == 0403 && $(<"$path/idProduct") == 6014 ]] || continue
        port=${path##*/}
        [[ "$port" =~ ^[0-9]+-[0-9]+(\.[0-9]+)*$ ]] || continue
        [[ -z "$requested" || "$requested" == "$port" ]] || continue
        matches+=("$port")
    done
    if (( ${#matches[@]} != 1 )); then
        echo "Expected one FT232H for $setting (found ${#matches[@]}). Set $setting to its physical USB port, e.g. 7-2.3." >&2
        for port in "${matches[@]}"; do printf '  %s\n' "$port" >&2; done
        return 1
    fi
    printf '%s\n' "${matches[0]}"
}
umask 077
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cp -- "$2" "$work/image.elf"
cd "$work"

# Validate the exact copy to be loaded; no external toolchain needed on Tray.
entry=$(python3 - image.elf <<'PY'
import struct
import sys

def require(ok, reason):
    if not ok:
        sys.exit("Unsafe or unsupported ELF: " + reason)

data = open(sys.argv[1], "rb").read()
require(len(data) >= 52 and data[:7] == b"\x7fELF\x01\x01\x01",
        "expected ELF32 little-endian")
header = struct.unpack_from("<HHIIIIIHHHHHH", data, 16)
kind, machine, version, entry, phoff = header[:5]
phentsize, phnum = header[8:10]
require(kind == 2 and machine == 40 and version == 1, "expected ARM executable")
require(phentsize == 32 and phnum > 0 and phoff >= 52
        and phoff + phnum * phentsize <= len(data), "invalid program headers")
lo, hi = 0x20000000, 0x20042000
pc = entry & ~1
require(entry & 1 and lo <= pc < hi, "entry is not Thumb SRAM")
executable_entry = False
for i in range(phnum):
    kind, offset, vaddr, paddr, filesz, memsz, flags, align = struct.unpack_from(
        "<IIIIIIII", data, phoff + i * phentsize)
    if kind != 1:
        continue
    require(vaddr == paddr and lo <= paddr < hi and filesz <= memsz
            and paddr + memsz <= hi and offset + filesz <= len(data),
            "LOAD segment outside SRAM or invalid size")
    if flags & 1 and paddr <= pc < paddr + filesz:
        executable_entry = True
require(executable_entry, "entry not in executable file-backed LOAD segment")
print(hex(pc))
PY
)
echo "Validated SRAM ELF; startup address: $entry"
sha256sum image.elf
port=$(select_ftdi_port "${RP2040_FTDI_PORT:-}" RP2040_FTDI_PORT)
echo "RP2040 FT232H: USB port $port"
openocd \
    -f /usr/share/openocd/scripts/interface/ftdi/ft232h-module-swd.cfg \
    -f /usr/share/openocd/scripts/target/rp2040.cfg \
    -c "adapter usb location $port" \
    -c "adapter speed 1000" \
    -c "init; reset halt; targets rp2040.core0; load_image image.elf 0 elf; verify_image image.elf 0 elf; resume $entry; shutdown"
echo "OpenOCD returned successfully; confirm physical operation separately."
