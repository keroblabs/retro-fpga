#!/usr/bin/env bash
# Streamed over SSH; runs inside the synthesis Cup (devel-rtl).
set -Eeuo pipefail
[[ $# == 3 ]] || exit 2
work=$1
project=$2
part=$3
[[ "$project" =~ ^[a-zA-Z][a-zA-Z0-9_]*$ && "$part" =~ ^5CEFA5F23[CI][0-9]N?$ ]] || exit 2
dir="$work/input/quartus/cyclonev/$project"
art="$work/artifacts"
mkdir -p "$art"
# Never reuse a completed workspace.
[[ ! -e "$art/BUILD_SUCCESS" && ! -e "$dir/output_files" ]] || { echo "Workspace is not fresh" >&2; exit 2; }
for ext in qpf qsf sdc; do
    [[ -s "$dir/$project.$ext" ]] || { echo "Missing $project.$ext" >&2; exit 2; }
done
collect() {
    local file
    shopt -s nullglob
    for file in "$dir/$project".{qpf,qsf,sdc} "$dir"/*.rpt "$dir"/*.summary "$dir"/output_files/*.{rpt,summary,pin,jdi,smsg}; do
        [[ -f "$file" ]] && cp -- "$file" "$art/" || true
    done
}
trap collect EXIT
cd "$work"
find input -type f -print0 | sort -z | xargs -0 -r sha256sum > "$art/sources.sha256"
if ! command -v quartus_sh >/dev/null 2>&1; then
    for candidate in "$HOME/Tools/intelFPGA_lite/25.1std/quartus/bin" "$HOME/intelFPGA_lite/25.1std/quartus/bin"; do
        if [[ -x "$candidate/quartus_sh" ]]; then
            export PATH="$candidate:$PATH"
            export QUARTUS_ROOTDIR="$candidate/.."
            break
        fi
    done
fi
for tool in quartus_sh quartus_map quartus_fit quartus_asm quartus_sta quartus_cpf; do
    command -v "$tool" >/dev/null || { echo "Missing tool: $tool" >&2; exit 2; }
done
{ printf 'Project: %s\nDevice: %s\nHost: %s\n' "$project" "$part" "$(hostname)"
  for tool in quartus_sh quartus_map quartus_fit quartus_asm quartus_sta quartus_cpf; do "$tool" --version; done
} > "$art/toolchain.txt" 2>&1
cd "$dir"
# One explicit device line; replace placeholder only in isolated workspace.
[[ $(grep -Ec '^[[:space:]]*set_global_assignment -name DEVICE[[:space:]]+' "$project.qsf") == 1 ]] || { echo "QSF requires exactly one DEVICE assignment" >&2; exit 2; }
sed -i "s/^set_global_assignment -name DEVICE __DEVICE__$/set_global_assignment -name DEVICE $part/" "$project.qsf"
grep -Fxq "set_global_assignment -name DEVICE $part" "$project.qsf" || { echo "QSF device does not match selected part" >&2; exit 2; }
: > "$art/compile.log"
step() {
    local name=$1 rc=0
    shift
    "$@" > "$art/$name.log" 2>&1 || rc=$?
    cat "$art/$name.log" >> "$art/compile.log"
    if (( rc != 0 )); then echo "Quartus $name failed: $art/$name.log" >&2; return "$rc"; fi
}
step map quartus_map "$project" -c "$project" --read_settings_files=on --write_settings_files=off
step fit quartus_fit "$project" -c "$project" --read_settings_files=on --write_settings_files=off
step asm quartus_asm "$project" -c "$project" --read_settings_files=on --write_settings_files=off
step sta quartus_sta "$project" -c "$project"
# Export start/endpoints and clock insertion for timing-closure debugging.
# The default multicorner report remains the authoritative sign-off report.
if [[ "$project" == apple_iie && -f ethernet_timing.tcl ]]; then
    if ! step ethernet_paths quartus_sta -t ethernet_timing.tcl; then
        echo "WARNING: additional Ethernet timing paths unavailable; inspect ethernet_paths.log" >&2
    fi
fi
[[ -s "output_files/$project.sof" ]] || { echo "Missing SOF" >&2; exit 1; }
step conversion quartus_cpf --option=bitstream_compression=off -c "output_files/$project.sof" "output_files/$project.rbf"
[[ -s "output_files/$project.rbf" ]] || { echo "Missing RBF" >&2; exit 1; }
cp "output_files/$project.sof" "$art/"
cp "output_files/$project.rbf" "$art/program.rbf"
cp "$project.qsf" "$art/"
(cd "$art" && sha256sum program.rbf > program.rbf.sha256)
# Completion is not a timing or pinout approval.
printf 'project=%s\ndevice=%s\nboard=qmtechCycloneV_5ce523\n' "$project" "$part" > "$art/BUILD_SUCCESS.tmp"
mv "$art/BUILD_SUCCESS.tmp" "$art/BUILD_SUCCESS"
echo "Quartus compilation and RBF conversion complete; review timing and pins."
