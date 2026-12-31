#!/usr/bin/env bash
# The match beside the drawing with ThreadSanitizer: the unit tests of the thread and of the pictures, a match that is
# drawn into a hidden window while it is calculated, and matches that come and go. Slow, so it is not in ctest.
#     set -a; source ./.opensupcom.env; set +a
#     tests/run_tsan_smoke.sh              # everything
#     tests/run_tsan_smoke.sh match        # one run: unit, match, goes
# The full reports are in $BUILD_DIR/tsan-logs/<run>.log*, and the end of the output lists each once with its count. Exit
# 1 on any report, 77 without a game or a Vulkan driver.
#   BUILD_DIR   <repo>/build-tsan; if it is configured already it stays as it is
#   TSAN_JOBS   6
#   TSAN_GAME   vanilla or faf (default)
set -uo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$REPO/build-tsan}"
LOGS="$BUILD_DIR/tsan-logs"
GAME="${TSAN_GAME:-faf}"

if [ ! -f "$BUILD_DIR/CMakeCache.txt" ]; then
    : "${VCPKG_ROOT:?set VCPKG_ROOT, or configure $BUILD_DIR yourself}"
    cmake -S "$REPO" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DOSC_ENABLE_TSAN=ON \
        -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" || exit 2
fi
if ! grep -q '^OSC_ENABLE_TSAN:BOOL=ON' "$BUILD_DIR/CMakeCache.txt"; then
    echo "$BUILD_DIR is not configured with -DOSC_ENABLE_TSAN=ON" >&2
    exit 2
fi
mkdir -p "$LOGS"
if ! cmake --build "$BUILD_DIR" -j "${TSAN_JOBS:-6}" > "$LOGS/build.log" 2>&1; then
    tail -40 "$LOGS/build.log"
    exit 2
fi

export OSC_MUTE_AUDIO=1
export MallocNanoZone=0
failed=0
skipped=0

run() {  # name, then the command
    local name="$1" status; shift
    echo "== $name =="
    rm -f "$LOGS/$name.log"*
    # The program goes on after a report; each process writes its own file beside the log.
    TSAN_OPTIONS="suppressions=$REPO/tests/data/tsan-suppressions.txt:log_path=$LOGS/$name.log.tsan:exitcode=0:second_deadlock_stack=1:history_size=5" \
        perl -e 'alarm shift; exec @ARGV or die "exec: $!"' 3000 "$@" > "$LOGS/$name.log" 2>&1 < /dev/null
    status=$?
    local reports
    reports=$(cat "$LOGS/$name.log.tsan"* 2>/dev/null | grep -ac '^SUMMARY: ThreadSanitizer')
    echo "   exit $status, $reports reports, $LOGS/$name.log"
    if [ "$status" -ne 0 ] || [ "$reports" -ne 0 ]; then failed=1; tail -5 "$LOGS/$name.log"; fi
}

part() {  # name, then a part of tools/check_match_thread.py
    if [ ! -d "${OSC_FA_PATH:-}" ] || [ ! -f "${VK_ICD_FILENAMES:-}" ]; then
        echo "== $1 == SKIPPED: OSC_FA_PATH and VK_ICD_FILENAMES are needed"
        skipped=1
        return
    fi
    run "$1" python3 "$REPO/tools/check_match_thread.py" --engine "$BUILD_DIR/opensupcom" --profile "$GAME" \
        --part "$2" --odd 1 --short
}

for name in ${@:-unit match goes}; do
    case "$name" in
        unit)  run unit "$BUILD_DIR/tests/osc_tests" "[match-thread],[picture],[beat-clock]" ;;
        match) part match same ;;
        goes)  part goes goes ;;
        *)     echo "no run is called $name" >&2; exit 2 ;;
    esac
done

echo
cat "$LOGS"/*.tsan* 2>/dev/null | grep -a '^SUMMARY: ThreadSanitizer' | sort | uniq -c | sort -rn | head -40
[ "$failed" -ne 0 ] && exit 1
[ "$skipped" -ne 0 ] && exit 77
exit 0
