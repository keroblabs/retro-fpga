#!/usr/bin/env bash
# Tray-only volatile RP2040 loader. No flash programming path.
set -Eeuo pipefail
mode=${1:-}
case "$mode:$#" in
    --detect:1|--sram:2) ;;
    *) echo "Usage: $0 --detect | --sram LOCAL_ELF (optional RP2040_FTDI_PORT environment variable)" >&2; exit 2 ;;
esac
command -v openocd >/dev/null
command -v timeout >/dev/null
# USB device addresses change on reconnect; identify the FT232H by port path.
# Keep the selector in this script so it can still be copied to Tray standalone.
list_ftdi_ports() {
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
    if (( ${#matches[@]} == 0 )); then
        echo "No FT232H found for $setting${requested:+ at $requested}." >&2
        return 1
    fi
    printf '%s\n' "${matches[@]}"
}
configure_openocd() {
    local port=$1
    ocd=(openocd
        -f /usr/share/openocd/scripts/interface/ftdi/ft232h-module-swd.cfg
        -f /usr/share/openocd/scripts/target/rp2040.cfg
        -c "adapter usb location $port"
        -c "adapter speed 1000")
}
# init alone may succeed when a target failed examination. Explicitly
# examine both cores and require their two real multidrop SWD identities.
probe_rp2040() {
    local output
    output=$(timeout --kill-after=2s 15s "${ocd[@]}" \
        -c 'gdb_port disabled; tcl_port disabled; telnet_port disabled' \
        -c 'init; rp2040.core0 arp_examine; rp2040.core1 arp_examine; echo RP2040_PROBE_OK; shutdown' 2>&1) || {
        printf '%s\n' "$output" >&2
        return 1
    }
    printf '%s\n' "$output"
    grep -Eq '(^|[[:space:]])RP2040_PROBE_OK[[:space:]]*$' <<< "$output" &&
        grep -Eiq 'DPIDR 0x0bc12477, DLPIDR 0x00000001' <<< "$output" &&
        grep -Eiq 'DPIDR 0x0bc12477, DLPIDR 0x10000001' <<< "$output"
}
find_rp2040() {
    local candidates port
    candidates=$(list_ftdi_ports "${RP2040_FTDI_PORT:-}" RP2040_FTDI_PORT) || return 1
    while IFS= read -r port; do
        echo "Probing RP2040 FT232H: USB port $port"
        configure_openocd "$port"
        if probe_rp2040; then
            echo "Selected RP2040 FT232H: $port"
            return 0
        fi
        echo "No matching RP2040 on $port; trying next candidate (if any)." >&2
    done <<< "$candidates"
    echo "No reachable RP2040 found." >&2
    return 1
}
if [[ "$mode" == --detect ]]; then find_rp2040; exit; fi
command -v python3 >/dev/null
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
find_rp2040
# Never retry a programming failure on another adapter. Re-examine both
# cores on the selected adapter before issuing any reset or load command.
"${ocd[@]}" \
    -c "init; rp2040.core0 arp_examine; rp2040.core1 arp_examine; reset halt; targets rp2040.core0; load_image image.elf 0 elf; verify_image image.elf 0 elf; resume $entry; shutdown"
echo "OpenOCD returned successfully; confirm physical operation separately."
