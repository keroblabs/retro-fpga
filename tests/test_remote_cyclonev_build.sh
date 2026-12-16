#!/usr/bin/env bash
# Exercises the remote helper with fake Quartus tools; not a hardware fit.
set -Eeuo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/bin"
export PATH="$tmp/bin:$PATH"
cat > "$tmp/bin/quartus_mock" <<'EOF'
#!/usr/bin/env bash
set -eu
tool=${0##*/}
if [[ "$1" == --version ]]; then echo "mock $tool"; exit; fi
if [[ "$tool" == quartus_asm ]]; then
    mkdir -p output_files
    printf 'mock SOF\n' > "output_files/$1.sof"
elif [[ "$tool" == quartus_cpf ]]; then
    [[ "$1" == --option=bitstream_compression=off && "$2" == -c ]]
    [[ "${MOCK_CONVERSION_FAIL:-0}" == 0 ]] || exit 7
    cp "$3" "$4"
fi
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
echo "Mock remote Cyclone V build tests passed (LED and Apple IIe)"
