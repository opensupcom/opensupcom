#!/usr/bin/env bash
# The unit tests and three short runs of the program with AddressSanitizer and UBSan. Slow, so
# it is not in ctest.
#     set -a; source ./.opensupcom.env; set +a
#     tests/run_asan_smoke.sh          # everything
#     tests/run_asan_smoke.sh lobby    # one run: unit, frontend, skirmish, lobby
# A run goes on after an error. The full reports are in $BUILD_DIR/asan-logs/<run>.log, and the
# end of the output lists each error once with its count. Exit 1 on any error, 77 without a game
# or a Vulkan driver.
#   BUILD_DIR   <repo>/build-asan; if it is configured already it stays as it is
#   ASAN_JOBS   6
set -uo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$REPO/build-asan}"
LOGS="$BUILD_DIR/asan-logs"
MAP=/maps/SCMP_009/SCMP_009_scenario.lua

if [ ! -f "$BUILD_DIR/CMakeCache.txt" ]; then
    : "${VCPKG_ROOT:?set VCPKG_ROOT, or configure $BUILD_DIR yourself}"
    cmake -S "$REPO" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=RelWithDebInfo \
        -DOSC_ENABLE_ASAN=ON \
        -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
        || exit 2
fi
if ! grep -q '^OSC_ENABLE_ASAN:BOOL=ON' "$BUILD_DIR/CMakeCache.txt"; then
    echo "$BUILD_DIR is not configured with -DOSC_ENABLE_ASAN=ON" >&2
    exit 2
fi
mkdir -p "$LOGS"
if ! cmake --build "$BUILD_DIR" -j "${ASAN_JOBS:-6}" > "$LOGS/build.log" 2>&1; then
    tail -40 "$LOGS/build.log"
    exit 2
fi

# detect_container_overflow=0: the libraries of vcpkg are built without it, which gives errors
# where there are none. detect_leaks does not work with AppleClang. halt_on_error=0 needs
# -fsanitize-recover=address (CMakeLists.txt); the program then ends well after an error, so the
# log decides.
export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_container_overflow=0:detect_stack_use_after_return=1:halt_on_error=0:abort_on_error=0}"
export UBSAN_OPTIONS="${UBSAN_OPTIONS:-print_stacktrace=1}"
export MallocNanoZone=0    # silences a macOS notice, changes nothing else
export OSC_MUTE_AUDIO=1

scratch="$(mktemp -d "${TMPDIR:-/tmp}/osc-asan-XXXXXX")"
trap 'rm -rf "$scratch"' EXIT
# One line per error, in either sanitizer's format.
report='^SUMMARY: AddressSanitizer|^[^ ]+:[0-9]+:[0-9]+: runtime error: '
failed=0
skipped=0
ran=""

run() {  # name, then the command
    local name="$1" status errors; shift
    echo "== $name =="
    # perl: macOS has no `timeout`, and a stalled Lua thread never exits.
    perl -e 'alarm shift; exec @ARGV or die "exec: $!"' 2400 "$@" \
        > "$LOGS/$name.log" 2>&1 < /dev/null
    status=$?
    errors=$(grep -acE "$report" "$LOGS/$name.log")
    echo "   exit $status, $errors errors, $LOGS/$name.log"
    ran="$ran $LOGS/$name.log"
    if [ "$status" -ne 0 ] || [ "$errors" -ne 0 ]; then failed=1; fi
}

engine() {  # name, then the engine flags that differ
    local name="$1"; shift
    if [ ! -d "${OSC_FA_PATH:-}" ] || [ ! -f "${OSC_FAF_INIT:-}" ]; then
        echo "== $name == SKIPPED: OSC_FA_PATH and OSC_FAF_INIT are needed"
        skipped=1
        return
    fi
    # A scratch --config keeps the run away from the real player profile.
    run "$name" "$BUILD_DIR/opensupcom" --init "$OSC_FAF_INIT" \
        --fa-path "$OSC_FA_PATH" ${OSC_FAF_PATH:+--faf-data "$OSC_FAF_PATH"} \
        --config "$scratch/config.json" "$@"
}

windowed() {  # like engine(), for runs that draw into a hidden window
    if [ ! -f "${VK_ICD_FILENAMES:-}" ]; then
        echo "== $1 == SKIPPED: VK_ICD_FILENAMES is needed"
        skipped=1
        return
    fi
    engine "$@" --capture-dir "$scratch/$1"
}

for name in ${@:-unit frontend skirmish lobby}; do
    case "$name" in
        unit)     run unit "$BUILD_DIR/tests/osc_tests" --order lex ;;
        frontend) windowed frontend --capture-frames 60,180 ;;
        skirmish) engine skirmish --map "$MAP" --ticks 200 ;;
        lobby)    windowed lobby --capture-lobby-launch --capture-frames 900 ;;
        *) echo "unknown run '$name'" >&2; exit 2 ;;
    esac
done

if [ -n "$ran" ]; then
    echo "== distinct errors =="
    # shellcheck disable=SC2086
    grep -ahE "$report" $ran |
        sed -E 's/0x[0-9a-fA-F]+/ADDR/g' | sort | uniq -c | sort -rn
fi
if [ "$failed" -ne 0 ]; then echo "asan: FAIL"; exit 1; fi
if [ "$skipped" -ne 0 ]; then echo "asan: SKIPPED runs above"; exit 77; fi
echo "asan: PASS"
