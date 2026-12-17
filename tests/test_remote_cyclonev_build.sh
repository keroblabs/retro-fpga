#!/usr/bin/env bash
# Exercises the remote helper with fake Quartus tools; not a hardware fit.
set -Eeuo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/bin"
MOCK_RSYNC_BIN=$(command -v rsync)
export MOCK_RSYNC_BIN PATH="$tmp/bin:$PATH"
cat > "$tmp/bin/quartus_mock" <<'EOF'
#!/usr/bin/env bash
set -eu
tool=${0##*/}
if [[ "$1" == --version ]]; then echo "mock $tool"; exit; fi
if [[ "$tool" == quartus_map && ${MOCK_CHECK_SD:-0} == 1 ]]; then
    for source in ../../../rtl/apple_fpga/rtl_fpga/sdcard/spi_sdcard_{block,command,engine,byte}.v; do
        [[ -s "$source" ]] || { echo "mock map: missing $source" >&2; exit 6; }
    done
fi
if [[ "$tool" == quartus_asm ]]; then
    mkdir -p output_files
    printf 'mock SOF\n' > "output_files/$1.sof"
elif [[ "$tool" == quartus_cpf ]]; then
    [[ "$1" == --option=bitstream_compression=off && "$2" == -c ]]
    [[ "${MOCK_CONVERSION_FAIL:-0}" == 0 ]] || exit 7
    cp "$3" "$4"
fi
echo "$tool mock succeeded"
EOF
chmod +x "$tmp/bin/quartus_mock"
for tool in sh map fit asm sta cpf; do ln -s quartus_mock "$tmp/bin/quartus_$tool"; done
fixture() {
    mkdir -p "$1/input/quartus/cyclonev" "$1/input/rtl/board_tests"
    cp -r "$root/quartus/cyclonev/led_test" "$1/input/quartus/cyclonev/"
    cp -r "$root/rtl/board_tests/led_test" "$1/input/rtl/board_tests/"
}
fixture "$tmp/good"
bash "$root/scripts/remote-fit-cyclonev.sh" "$tmp/good" led_test 5CEFA5F23I7
[[ -s "$tmp/good/artifacts/BUILD_SUCCESS" ]]
(cd "$tmp/good/artifacts" && sha256sum -c program.rbf.sha256)
grep -Fxq 'set_global_assignment -name DEVICE 5CEFA5F23I7' "$tmp/good/artifacts/led_test.qsf"
fixture "$tmp/bad"
if MOCK_CONVERSION_FAIL=1 bash "$root/scripts/remote-fit-cyclonev.sh" "$tmp/bad" led_test 5CEFA5F23I7; then
    echo "Conversion failure incorrectly accepted" >&2; exit 1
fi
[[ ! -e "$tmp/bad/artifacts/BUILD_SUCCESS" && -e "$tmp/bad/artifacts/conversion.log" ]]
# First-fit project uses an explicit device instead of the LED test placeholder.
mkdir -p "$tmp/apple/input/quartus/cyclonev"
cp -r "$root/quartus/cyclonev/apple_iie" "$tmp/apple/input/quartus/cyclonev/"
bash "$root/scripts/remote-fit-cyclonev.sh" "$tmp/apple" apple_iie 5CEFA5F23I7
[[ -s "$tmp/apple/artifacts/BUILD_SUCCESS" && -s "$tmp/apple/artifacts/apple_iie.sof" ]]
grep -Fxq 'device=5CEFA5F23I7' "$tmp/apple/artifacts/BUILD_SUCCESS"
grep -Fxq 'project=apple_iie' "$tmp/apple/artifacts/BUILD_SUCCESS"

# Exercise the local driver as well as the remote helper. The four explicit
# HDL dependencies are untracked, just as in the failing Apple IIe upload.
unset GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE
export HOME="$tmp/home" RTL_BUILD_HOST=fake-rtl MOCK_SSH_LOG="$tmp/ssh.log"
mkdir -p "$HOME"
cat > "$tmp/bin/ssh" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
[[ $# == 4 && $1 == -o && $2 == BatchMode=yes && $3 == fake-rtl ]]
printf '%s\n' "$4" >> "$MOCK_SSH_LOG"
exec bash -c "$4"
EOF
cat > "$tmp/bin/rsync" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
args=("$@")
for ((i=${#args[@]}-2; i<${#args[@]}; ++i)); do
    args[i]=${args[i]#fake-rtl:}
done
exec "$MOCK_RSYNC_BIN" "${args[@]}"
EOF
chmod +x "$tmp/bin/ssh" "$tmp/bin/rsync"
repo="$tmp/repo"
project=quartus/cyclonev/apple_iie
sd=rtl/apple_fpga/rtl_fpga/sdcard
mkdir -p "$repo/"{"$project","$sd",scripts}
cp "$root/scripts/"{build,remote-fit}-cyclonev.sh "$repo/scripts/"
cp "$root/$project/"apple_iie.{qpf,sdc} "$repo/$project/"
qsf="$repo/$project/apple_iie.qsf"
cat > "$qsf" <<'EOF'
set_global_assignment -name DEVICE 5CEFA5F23I7
set_global_assignment -name VERILOG_FILE ../../../rtl/apple_fpga/rtl_fpga/sdcard/spi_sdcard_block.v
set_global_assignment -name VERILOG_FILE "../../../rtl/apple_fpga/rtl_fpga/sdcard/spi_sdcard_command.v"
set_global_assignment -name VERILOG_FILE {../../../rtl/apple_fpga/rtl_fpga/sdcard/spi_sdcard_engine.v} ;# literal Tcl path
set_global_assignment -name VERILOG_FILE ../../../rtl/apple_fpga/rtl_fpga/sdcard/spi_sdcard_byte.v
EOF
for module in spi_sdcard_{block,command,engine,byte}; do
    printf 'module %s; endmodule\n' "$module" > "$repo/$sd/$module.v"
done
printf 'ignored.v\n' > "$repo/.gitignore"
printf 'not a project input\n' > "$repo/$sd/unrelated.v"
cp "$repo/$sd/unrelated.v" "$repo/$sd/ignored.v"
printf 'tracked version\n' > "$repo/$sd/existing.vh"
git -C "$repo" init -q
git -C "$repo" add -- .gitignore "$project" "$sd/existing.vh"
printf 'working-tree version\n' > "$repo/$sd/existing.vh"
MOCK_CHECK_SD=1 bash "$repo/scripts/build-cyclonev.sh" apple_iie 5CEFA5F23I7
results=("$repo"/rtl/build/rtl-cyclonev/apple_iie_*)
[[ ${#results[@]} == 1 && -s "${results[0]}/BUILD_SUCCESS" ]]
manifest="${results[0]}/sources.sha256"
for source in spi_sdcard_{block,command,engine,byte}.v; do
    grep -Fq "  input/$sd/$source" "$manifest"
done
digest=$(sha256sum < "$repo/$sd/existing.vh")
grep -Fxq "${digest%% *}  input/$sd/existing.vh" "$manifest"
if grep -Eq 'input/.*(ignored|unrelated)\.v$' "$manifest"; then
    echo 'Unexpected untracked source was transferred' >&2; exit 1
fi
[[ $(git -C "$repo" ls-files -- "$sd") == "$sd/existing.vh" ]]

expect_local_error() {
    : > "$MOCK_SSH_LOG"
    if bash "$repo/scripts/build-cyclonev.sh" apple_iie 5CEFA5F23I7 > "$tmp/error.log" 2>&1; then
        echo "Expected pre-transfer failure: $1" >&2; exit 1
    fi
    grep -Fq -- "$1" "$tmp/error.log" || { cat "$tmp/error.log" >&2; exit 1; }
    [[ ! -s "$MOCK_SSH_LOG" ]]
}
mv "$repo/$sd/spi_sdcard_block.v" "$tmp/block.v"
expect_local_error "Missing Quartus RTL dependency: $sd/spi_sdcard_block.v"
ln -s "$tmp/block.v" "$repo/$sd/spi_sdcard_block.v"
expect_local_error "Quartus RTL dependency uses a symbolic link: $sd/spi_sdcard_block.v"
rm -- "$repo/$sd/spi_sdcard_block.v"
mv "$tmp/block.v" "$repo/$sd/spi_sdcard_block.v"
cp "$qsf" "$tmp/literal.qsf"
printf 'set_global_assignment -name VERILOG_FILE ../../../%s/ignored.v\n' "$sd" >> "$qsf"
expect_local_error "Quartus RTL dependency is ignored by Git: $sd/ignored.v"
cp "$tmp/literal.qsf" "$qsf"
printf 'set_global_assignment -name VERILOG_FILE ../../../.git/config\n' >> "$qsf"
expect_local_error 'Quartus RTL dependency outside transfer roots:'
echo "Mock Cyclone V build tests passed (artifact handling and QSF source transfer)"
