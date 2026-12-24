#!/usr/bin/env bash
# No hardware required: simulate USB enumeration and OpenOCD target probes.
set -Eeuo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
export MOCK_LOG="$tmp/calls"
mkdir -p "$tmp/bin" "$tmp/sys/7-2.3" "$tmp/sys/7-2.4"
export PATH="$tmp/bin:$PATH"
unset RP2040_FTDI_PORT
for port in 7-2.3 7-2.4; do
    printf '0403\n' > "$tmp/sys/$port/idVendor"
    printf '6014\n' > "$tmp/sys/$port/idProduct"
done
sed "s|/sys/bus/usb/devices|$tmp/sys|g" "$root/scripts/program-rp2040.sh" > "$tmp/program-rp2040.sh"
cat > "$tmp/bin/openocd" <<'MOCK'
#!/usr/bin/env bash
set -eu
echo "$*" >> "$MOCK_LOG"
case "$*" in
    *"adapter usb location 7-2.4 "*) ;;
    *) echo "Error: no SWD target"; exit 1 ;;
esac
case "$*" in
    *"load_image"*) exit "${MOCK_FAIL:-0}" ;;
    *)
        echo 'Info : SWD DPIDR 0x0bc12477, DLPIDR 0x00000001'
        [[ ${MOCK_PARTIAL:-0} == 1 ]] || echo 'Info : SWD DPIDR 0x0bc12477, DLPIDR 0x10000001'
        [[ ${MOCK_NO_MARKER:-0} == 1 ]] || echo RP2040_PROBE_OK
        ;;
esac
MOCK
chmod +x "$tmp/bin/openocd"
# A minimal valid ARM Thumb SRAM ELF with one executable LOAD segment.
python3 - "$tmp/image.elf" <<'PYELF'
import struct, sys
with open(sys.argv[1], "wb") as f:
    f.write(b"\x7fELF\x01\x01\x01" + bytes(9))
    f.write(struct.pack("<HHIIIIIHHHHHH", 2, 40, 1, 0x20000001, 52, 0, 0, 52, 32, 1, 0, 0, 0))
    f.write(struct.pack("<IIIIIIII", 1, 84, 0x20000000, 0x20000000, 4, 4, 5, 4))
    f.write(bytes(4))
PYELF
run() { bash "$tmp/program-rp2040.sh" "$@"; }
fail() { if run "$@"; then echo "Unexpected success: $*" >&2; exit 1; fi; }
run --detect
grep -Fq 'adapter usb location 7-2.3' "$MOCK_LOG"
grep -Fq 'adapter usb location 7-2.4' "$MOCK_LOG"
! grep -Eq 'reset halt|load_image' "$MOCK_LOG" || exit 1
: > "$MOCK_LOG"
run --sram "$tmp/image.elf"
[[ $(grep -Fc 'load_image' "$MOCK_LOG") == 1 ]]
grep 'load_image' "$MOCK_LOG" | grep -Fq 'adapter usb location 7-2.4'
: > "$MOCK_LOG"
RP2040_FTDI_PORT=7-2.4 run --detect
! grep -Fq 'adapter usb location 7-2.3' "$MOCK_LOG" || exit 1
RP2040_FTDI_PORT=7-2.3 fail --detect
RP2040_FTDI_PORT=7-8 fail --detect
: > "$MOCK_LOG"
MOCK_PARTIAL=1 fail --sram "$tmp/image.elf"
MOCK_NO_MARKER=1 fail --sram "$tmp/image.elf"
! grep -Fq 'load_image' "$MOCK_LOG" || exit 1
: > "$MOCK_LOG"
MOCK_FAIL=7 fail --sram "$tmp/image.elf"
[[ $(grep -Fc 'load_image' "$MOCK_LOG") == 1 ]]
rm -rf "$tmp/sys/7-2.4"
: > "$MOCK_LOG"
fail --sram "$tmp/image.elf"
! grep -Fq 'load_image' "$MOCK_LOG" || exit 1
echo "Mock RP2040 programming tests passed"
