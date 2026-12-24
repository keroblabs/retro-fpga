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
configure_loader() {
    local port bus dev
    port=$(select_ftdi_port "${FPGA_FTDI_PORT:-}" FPGA_FTDI_PORT)
    bus=$(<"/sys/bus/usb/devices/$port/busnum")
    dev=$(<"/sys/bus/usb/devices/$port/devnum")
    [[ "$bus" =~ ^[0-9]+$ && "$dev" =~ ^[0-9]+$ ]] || { echo "Invalid USB bus/device" >&2; return 1; }
    loader=(openFPGALoader -c ft232 -b qmtechCycloneV_5ce523 --freq "$freq" --busdev-num "$((10#$bus)):$((10#$dev))")
    echo "FPGA FT232H: USB port $port, bus $bus, device $dev"
}
# Resolve once immediately before detection/programming, and use the same
# address for both so a disconnect cannot silently select the other FTDI.
detect() {
    local output
    output=$("${loader[@]}" --detect 2>&1) || { printf '%s\n' "$output" >&2; return 1; }
    printf '%s\n' "$output"
    [[ $(grep -Ec '^[[:space:]]*index [0-9]+:' <<< "$output") == 1 ]] &&
        grep -Eiq '^[[:space:]]*idcode[[:space:]]+0x0?2b220dd[[:space:]]*$' <<< "$output" ||
        { echo "Expected a single 5CE*A5 FPGA (IDCODE 0x02B220DD)" >&2; return 1; }
}
if [[ "$mode" == --detect ]]; then configure_loader; detect; exit; fi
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
configure_loader
detect | tee detect.log
if [[ "$mode" == --flash ]]; then
    echo "EXPERIMENTAL persistent programming: owner confirms prior SRAM test, pin/timing review, verified recovery backup and AS mode."
    "${loader[@]}" -f --verify program.rbf 2>&1 | tee program.log
else
    "${loader[@]}" -m program.rbf 2>&1 | tee program.log
fi
echo "Loader returned success. Physical behavior and cold boot must be checked separately."
