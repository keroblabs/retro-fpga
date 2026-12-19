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
# Start with tracked paths, using their working-tree contents. New HDL files
# explicitly declared by the QSF can also be uploaded; not an untracked sweep.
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

# Read the literal one-line HDL assignments in the maintained QSF manifests
# without executing Tcl. Reject missing files before opening an SSH session.
rtl_assignment='^[[:blank:]]*set_global_assignment[[:blank:]]+-name[[:blank:]]+(VERILOG_FILE|SYSTEMVERILOG_FILE|VHDL_FILE)([[:space:]]|$)'
literal_path='^[[:space:]]*([[:alnum:]_./+-]+|"([[:alnum:]_./+ -]+)"|\{([[:alnum:]_./+ -]+)\})[[:space:]]*(;[[:blank:]]*#.*)?$'
input_error() { printf '%s\n' "$1" >&2; exit 2; }
while IFS= read -r line || [[ -n "$line" ]]; do
    [[ "$line" =~ $rtl_assignment ]] || continue
    value=${line#"${BASH_REMATCH[0]}"}
    [[ "$value" =~ $literal_path ]] || input_error "Expected a literal HDL path in $project_dir/$project.qsf: $line"
    source=${BASH_REMATCH[2]:-${BASH_REMATCH[3]:-${BASH_REMATCH[1]}}}
    [[ "$source" != /* ]] || input_error "Quartus RTL dependency must be relative to $project_dir: $source"
    location="$root/$project_dir/$source"
    normalized=$(realpath -ms -- "$location")
    allowed=0
    for tree in "${roots[@]}"; do
        if [[ "$normalized" == "$root/$tree/"* ]]; then
            allowed=1
            break
        fi
    done
    (( allowed )) || input_error "Quartus RTL dependency outside transfer roots: $source"
    path=${normalized#"$root/"}
    if ! resolved=$(realpath -e -- "$location" 2>/dev/null) || [[ ! -f "$resolved" || ! -r "$resolved" ]]; then
        input_error "Missing Quartus RTL dependency: $path"
    fi
    [[ "$resolved" == "$normalized" ]] || input_error "Quartus RTL dependency uses a symbolic link: $path"
    if ! grep -Fxzq -- "$path" "$list"; then
        rc=0
        git -C "$root" check-ignore -q -- "$path" || rc=$?
        case "$rc" in
            0) input_error "Quartus RTL dependency is ignored by Git: $path" ;;
            1) printf '%s\0' "$path" >> "$list" ;;
            *) exit "$rc" ;;
        esac
        printf 'Including untracked QSF HDL source: %s\n' "$path"
    fi
done < "$root/$project_dir/$project.qsf"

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
printf 'On the Tray:\nbash program-cyclonev.sh --sram %q\n' "$remote/artifacts"
