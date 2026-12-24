#!/usr/bin/env bash
# Standalone script for the Fedora Tray. Only outbound SCP to the synthesis Cup.
set -Eeuo pipefail
usage() {
    echo "Usage: $0 --detect | --sram REMOTE_ARTIFACTS | --flash REMOTE_ARTIFACTS --confirm-flash" >&2
    echo "Environment: RTL_BUILD_HOST (devel-rtl), FPGA_JTAG_FREQ (6000000), FPGA_PROGRAM_DIR, FPGA_FTDI_PORT" >&2
    exit 2
}
mode=${1:-}
host=${RTL_BUILD_HOST:-devel-rtl}
freq=${FPGA_JTAG_FREQ:-6000000}
[[ "$host" =~ ^[a-zA-Z0-9][a-zA-Z0-9_.-]*$ && "$freq" =~ ^[0-9]{1,8}$ ]] || usage
(( 10#$freq >= 100000 && 10#$freq <= 30000000 )) || usage
case "$mode" in
    --detect) [[ $# == 1 ]] || usage ;;
    --sram) [[ $# == 2 ]] || usage ;;
    --flash) [[ $# == 3 && "$3" == --confirm-flash ]] || usage ;;
    *) usage ;;
esac
command -v openFPGALoader >/dev/null || { echo "openFPGALoader missing on Tray" >&2; exit 2; }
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
configure_loader() {
    local port=$1 bus dev
    bus=$(<"/sys/bus/usb/devices/$port/busnum") || return 1
    dev=$(<"/sys/bus/usb/devices/$port/devnum") || return 1
    [[ "$bus" =~ ^[0-9]+$ && "$dev" =~ ^[0-9]+$ ]] || { echo "Invalid USB bus/device" >&2; return 1; }
    loader=(openFPGALoader -c ft232 -b qmtechCycloneV_5ce523 --freq "$freq" --busdev-num "$((10#$bus)):$((10#$dev))")
    echo "Probing FPGA FT232H: USB port $port, bus $bus, device $dev"
}
# Detect only; never attempt an actual load on an unverified target.
detect() {
    local output
    output=$(timeout --kill-after=2s 15s "${loader[@]}" --detect 2>&1) || { printf '%s\n' "$output" >&2; return 1; }
    printf '%s\n' "$output"
    [[ $(grep -Ec '^[[:space:]]*index [0-9]+:' <<< "$output") == 1 ]] &&
        grep -Eiq '^[[:space:]]*idcode[[:space:]]+0x0?2b220dd[[:space:]]*$' <<< "$output" ||
        { echo "Expected a single 5CE*A5 FPGA (IDCODE 0x02B220DD)" >&2; return 1; }
}
find_fpga() {
    local candidates port
    candidates=$(list_ftdi_ports "${FPGA_FTDI_PORT:-}" FPGA_FTDI_PORT) || return 1
    while IFS= read -r port; do
        if configure_loader "$port" && detect; then
            echo "Selected FPGA FT232H: $port"
            return 0
        fi
        echo "No matching Cyclone V on $port; trying next candidate (if any)." >&2
    done <<< "$candidates"
    echo "No reachable Cyclone V found." >&2
    return 1
}
if [[ "$mode" == --detect ]]; then find_fpga; exit; fi
remote=$2
[[ "$remote" =~ ^/[a-zA-Z0-9_./-]+/rtl-build/src/cyclonev\.[a-zA-Z0-9]+/artifacts$ && "$remote" != *"/../"* && "$remote" != *"/./"* ]] || usage
base=${FPGA_PROGRAM_DIR:-"$HOME/fpga-programming"}
umask 077
mkdir -p "$base"
local_dir=$(mktemp -d "$base/run_$(date +%Y%m%d_%H%M%S).XXXXXXXX")
echo "Tray artifacts and logs: $local_dir"
# Never follow a mutable 'latest' pointer or reuse a local file.
for name in BUILD_SUCCESS program.rbf.sha256 program.rbf; do
    scp -o BatchMode=yes "$host:$remote/$name" "$local_dir/$name"
done
cd "$local_dir"
[[ -s program.rbf && -s BUILD_SUCCESS ]] || { echo "Empty programming artifact" >&2; exit 1; }
grep -Fxq 'board=qmtechCycloneV_5ce523' BUILD_SUCCESS
grep -Eq '^device=5CEFA5F23[CI][0-9]N?$' BUILD_SUCCESS
grep -Eq '^project=[a-zA-Z][a-zA-Z0-9_]*$' BUILD_SUCCESS
# Do not allow a downloaded checksum manifest to select arbitrary local paths.
[[ $(wc -l < program.rbf.sha256) == 1 ]] &&
    grep -Eq '^[0-9a-f]{64}  program\.rbf$' program.rbf.sha256 || { echo "Invalid checksum manifest" >&2; exit 1; }
sha256sum --check program.rbf.sha256
cat BUILD_SUCCESS
# Do not use a pipeline here: the selected loader array must remain in
# this shell, not a pipeline subshell.
find_fpga > >(tee detect.log) 2>&1
if [[ "$mode" == --flash ]]; then
    echo "EXPERIMENTAL persistent programming: owner confirms prior SRAM test, pin/timing review, verified recovery backup and AS mode."
    "${loader[@]}" -f --verify program.rbf 2>&1 | tee program.log
else
    "${loader[@]}" -m program.rbf 2>&1 | tee program.log
fi
echo "Loader returned success. Physical behavior and cold boot must be checked separately."
