#!/usr/bin/env bash
# No physical hardware or SSH needed.
set -Eeuo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
export MOCK_ART="$tmp/art" MOCK_LOG="$tmp/calls" FPGA_PROGRAM_DIR="$tmp/runs"
mkdir -p "$tmp/bin" "$MOCK_ART" "$tmp/sys/7-2.3" "$tmp/sys/7-2.4"
# Use a private sysfs fixture; never depend on attached hardware.
for port in 7-2.3 7-2.4; do
    printf '0403\n' > "$tmp/sys/$port/idVendor"
    printf '6014\n' > "$tmp/sys/$port/idProduct"
    printf '7\n' > "$tmp/sys/$port/busnum"
done
printf '93\n' > "$tmp/sys/7-2.3/devnum"
printf '94\n' > "$tmp/sys/7-2.4/devnum"
sed "s|/sys/bus/usb/devices|$tmp/sys|g" "$root/scripts/program-cyclonev.sh" > "$tmp/program-cyclonev.sh"
unset FPGA_FTDI_PORT
export PATH="$tmp/bin:$PATH"
cat > "$tmp/bin/scp" <<'EOF'
#!/usr/bin/env bash
set -eu
src=${@: -2:1}
dst=${@: -1}
cp "$MOCK_ART/${src##*/}" "$dst"
EOF
cat > "$tmp/bin/openFPGALoader" <<'EOF'
#!/usr/bin/env bash
set -eu
echo "$*" >> "$MOCK_LOG"
case " $* " in
    *" --detect "*)
        case " $* " in
            *" --busdev-num ${MOCK_FPGA_DEVICE:-7:94} "*) printf 'index 0:\n\tidcode %s\n' "${MOCK_ID:-0x2b220dd}" ;;
            *) printf 'index 0:\n\tidcode 0x1234\n' ;;
        esac ;;
    *) exit "${MOCK_FAIL:-0}" ;;
esac
EOF
chmod +x "$tmp/bin/"*
printf 'project=led_test\ndevice=5CEFA5F23I7\nboard=qmtechCycloneV_5ce523\n' > "$MOCK_ART/BUILD_SUCCESS"
printf 'mock RBF\n' > "$MOCK_ART/program.rbf"
(cd "$MOCK_ART" && sha256sum program.rbf > program.rbf.sha256)
remote=/home/test/rtl-build/src/cyclonev.ABC123/artifacts
run() { bash "$tmp/program-cyclonev.sh" "$@"; }
fail() { if run "$@"; then echo "Unexpected success: $*" >&2; exit 1; fi; }
run --detect
grep -Fq -- '--busdev-num 7:93 --detect' "$MOCK_LOG"
grep -Fq -- '--busdev-num 7:94 --detect' "$MOCK_LOG"
: > "$MOCK_LOG"
run --sram "$remote"
grep -Fq -- '--busdev-num 7:94 -m program.rbf' "$MOCK_LOG"
! grep -Fq -- '--busdev-num 7:93 -m' "$MOCK_LOG" || exit 1
# Re-enumeration changes the address, not which target responds.
printf '97\n' > "$tmp/sys/7-2.4/devnum"
export MOCK_FPGA_DEVICE=7:97
: > "$MOCK_LOG"
run --detect
grep -Fq -- '--busdev-num 7:97 --detect' "$MOCK_LOG"
: > "$MOCK_LOG"
FPGA_FTDI_PORT=7-2.4 run --detect
! grep -Fq -- '--busdev-num 7:93' "$MOCK_LOG" || exit 1
FPGA_FTDI_PORT=7-2.3 fail --detect
FPGA_FTDI_PORT=7-8 fail --detect
fail --flash "$remote"
run --flash "$remote" --confirm-flash
grep -Fq -- '-f --verify program.rbf' "$MOCK_LOG"
export MOCK_ID=0x1234
: > "$MOCK_LOG"
fail --sram "$remote"
! grep -Fq -- '-m program.rbf' "$MOCK_LOG" || exit 1
unset MOCK_ID
export MOCK_FAIL=7
: > "$MOCK_LOG"
fail --sram "$remote"
[[ $(grep -Fc -- '-m program.rbf' "$MOCK_LOG") == 1 ]]
grep -Fq -- '--busdev-num 7:97 -m program.rbf' "$MOCK_LOG"
unset MOCK_FAIL
printf 'corrupt\n' >> "$MOCK_ART/program.rbf"
: > "$MOCK_LOG"
fail --sram "$remote"
[[ ! -s "$MOCK_LOG" ]]
rm "$MOCK_ART/BUILD_SUCCESS"
fail --sram "$remote"
echo "Mock Tray programming tests passed"
