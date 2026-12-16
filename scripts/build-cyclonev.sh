#!/usr/bin/env bash
# Run on the development Cup (devel); never program hardware here.
set -Eeuo pipefail
[[ $# == 2 ]] || { echo "Usage: $0 PROJECT QUARTUS_DEVICE (e.g. led_test 5CEFA5F23I7)" >&2; exit 2; }
project=$1
part=$2
host=${RTL_BUILD_HOST:-devel-rtl}
[[ "$project" =~ ^[a-zA-Z][a-zA-Z0-9_]*$ && "$part" =~ ^5CEFA5F23[CI][0-9]N?$ && "$host" =~ ^[a-zA-Z0-9][a-zA-Z0-9_.-]*$ ]] || { echo "Invalid project, device or SSH alias" >&2; exit 2; }
root=$(cd "$(dirname "$0")/.." && pwd -P)
project_dir="quartus/cyclonev/$project"
for ext in qpf qsf sdc; do
    [[ -s "$root/$project_dir/$project.$ext" ]] || { echo "Missing $project_dir/$project.$ext" >&2; exit 2; }
done
list=$(mktemp)
trap 'rm -f -- "$list"' EXIT
# Only tracked paths, but use the current working-tree contents, like the MAX II flow.
# New RTL must first be git-added. No ignored Quartus databases or build outputs.
# The Apple hardware CPU still lives in the reference 65C816 directory.
# Include it for the new production project, not the unrelated archive.
roots=("$project_dir" rtl/board_tests rtl/apple_fpga/rtl_fpga rtl/apple_fpga/rtl_single)
if [[ "$project" == apple_iie ]]; then
    roots+=(rtl/apple_fpga/rtl_verilog_dev/65C816)
fi
git -C "$root" ls-files -z -- "${roots[@]}" > "$list"
for ext in qpf qsf sdc; do
    grep -Fzxq "$project_dir/$project.$ext" "$list" || { echo "Project input is not tracked: $project.$ext" >&2; exit 2; }
done
remote=$(ssh -o BatchMode=yes "$host" 'mkdir -p "$HOME/rtl-build/src" && mktemp -d "$HOME/rtl-build/src/cyclonev.XXXXXXXX"')
[[ "$remote" =~ ^/[a-zA-Z0-9_./-]+/rtl-build/src/cyclonev\.[a-zA-Z0-9]+$ ]] || { echo "Unexpected remote directory: $remote" >&2; exit 2; }
ssh -o BatchMode=yes "$host" "mkdir -p '$remote/input' '$remote/artifacts'"
rsync -a --from0 --files-from="$list" "$root/" "$host:$remote/input/"
mkdir -p "$root/rtl/build/rtl-cyclonev"
result=$(mktemp -d "$root/rtl/build/rtl-cyclonev/${project}_$(date +%Y%m%d_%H%M%S).XXXXXXXX")
printf -v command 'bash -s -- %q %q %q' "$remote" "$project" "$part"
rc=0
ssh -o BatchMode=yes "$host" "$command" < "$root/scripts/remote-fit-cyclonev.sh" || rc=$?
rsync -a "$host:$remote/artifacts/" "$result/" || { echo "Artifact retrieval failed: $remote" >&2; exit 1; }
if (( rc != 0 )); then
    echo "Build failed; diagnostics: $result" >&2
    exit "$rc"
fi
for file in BUILD_SUCCESS program.rbf program.rbf.sha256 "$project.sof" compile.log conversion.log sources.sha256; do
    [[ -s "$result/$file" ]] || { echo "Missing successful-build artifact: $file" >&2; exit 1; }
done
(cd "$result" && sha256sum --check program.rbf.sha256)
echo "Build artifacts: $result"
echo "Remote workspace: $remote"
echo "Review pin assignments and timing before programming."
printf 'On the Tray: bash program-cyclonev.sh --sram %q\n' "$remote/artifacts"
