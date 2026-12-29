#!/usr/bin/env bash
# Runs all tests with ctest, writes a log, and looks at what was skipped, because ctest counts
# that as passed.
#   tools/run_suite.sh [--build-dir DIR] [--log FILE] [--no-census] [--ctest-args ...] -- <more for ctest>
#   --build-dir   which build (build-rel)
#   --log         where the log goes ($BUILD_DIR/suite-run-<time>.log)
#   --no-census   only ctest, for a part of the tests (-R)
# It does not start when tests already run on the same build, because the two would spoil each
# other's results; then the exit code is 2. Otherwise it is ctest's if a test has failed, and
# else that of tools/skip_census.py: 1 if something was skipped that this computer should have
# run.
set -uo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

BUILD_DIR="build-rel"
LOG_FILE=""
NO_CENSUS=0
CTEST_ARGS=()

while [ $# -gt 0 ]; do
    case "$1" in
        --build-dir) BUILD_DIR="$2"; shift 2 ;;
        --log) LOG_FILE="$2"; shift 2 ;;
        --no-census) NO_CENSUS=1; shift ;;
        -*) CTEST_ARGS+=("$1"); shift ;;
        --) shift; CTEST_ARGS+=("$@"); break ;;
        *) CTEST_ARGS+=("$1"); shift ;;
    esac
done

ABS_BUILD="$(cd "$BUILD_DIR" 2>/dev/null && pwd -P)"
if [ -z "$ABS_BUILD" ]; then
    echo "run_suite: no such build directory: $BUILD_DIR" >&2
    echo "  configure first (cmake -S . -B $BUILD_DIR ...)" >&2
    exit 2
fi

if [ -z "$LOG_FILE" ]; then
    LOG_FILE="$ABS_BUILD/suite-run-$(date +%Y%m%d-%H%M%S).log"
fi

# -- One at a time --
# A folder, because making one either works or does not.
LOCK_DIR="$ABS_BUILD/.suite-run.lock"
PID_FILE="$LOCK_DIR/pid"

lock_pid_is_live() {
    # Does process $1 live, and is it still a test run?
    local pid="$1"
    kill -0 "$pid" 2>/dev/null || return 1
    ps -p "$pid" -o command= 2>/dev/null |
        LC_ALL=C command grep -Eq 'ctest|run_suite' || return 1
    return 0
}

acquire_lock() {
    if ! mkdir "$LOCK_DIR" 2>/dev/null; then
        # Somebody has it. If that process is gone it is ours.
        local other=""
        if [ -f "$PID_FILE" ]; then
            other="$(cut -d' ' -f1 < "$PID_FILE")"
        fi
        if [ -n "$other" ] && lock_pid_is_live "$other"; then
            local age=""
            age="$(ps -o etime= -p "$other" 2>/dev/null | tr -d ' ')"
            echo "REFUSED: another suite run is LIVE against $ABS_BUILD" >&2
            echo "  pid $other, elapsed ${age:-?}" >&2
            echo "  it will clobber Testing/Temporary state; wait for it to" >&2
            echo "  finish or kill it first. (ps -Ao pid,etime,command)" >&2
            exit 2
        fi
        echo "run_suite: stale lock (pid ${other:-unknown} dead), taking over" >&2
        rm -rf "$LOCK_DIR" && mkdir "$LOCK_DIR" 2>/dev/null || {
            echo "run_suite: could not clear stale lock $LOCK_DIR" >&2
            exit 2
        }
    fi
    echo "$$ $(date +%s)" > "$PID_FILE"
}

release_lock() {
    # Only if it is ours.
    if [ -f "$PID_FILE" ] && [ "$(cut -d' ' -f1 < "$PID_FILE")" = "$$" ]; then
        rm -rf "$LOCK_DIR"
    fi
}
trap release_lock EXIT INT TERM

# Also when ctest was started without this script. It works in the folder of its build, and that
# is how one knows.
live_ctest_against_build() {
    local pid cwd rest dir
    LC_ALL=C command grep -a 'ctest' < <(ps -Ao pid=,command=) | while read -r pid rest; do
        [ -n "$pid" ] || continue
        case "$rest" in
            *--test-dir*) ;;
            *) continue ;;
        esac
        cwd="$(lsof -a -p "$pid" -d cwd -Fn 2>/dev/null | LC_ALL=C command grep '^n' | cut -c2-)"
        [ -n "$cwd" ] || continue
        # By the folder in which it works.
        if [ "$cwd" = "$ABS_BUILD" ]; then
            echo "$pid $rest"
            continue
        fi
        # Or by its option, before it has gone there.
        dir="$(echo "$rest" | sed -n 's/.*--test-dir[ =]*\([^ ]*\).*/\1/p' | head -1)"
        [ -n "$dir" ] || continue
        case "$dir" in
            /*) [ "$(cd "$dir" 2>/dev/null && pwd -P)" = "$ABS_BUILD" ] &&
                   echo "$pid $rest" ;;
            *) [ "$(cd "$cwd/$dir" 2>/dev/null && pwd -P)" = "$ABS_BUILD" ] &&
                   echo "$pid $rest" ;;
        esac
    done
}

acquire_lock

LIVE="$(live_ctest_against_build)"
if [ -n "$LIVE" ]; then
    echo "REFUSED: a live ctest is already running against $ABS_BUILD" >&2
    echo "  $LIVE" >&2
    echo "  (started without the runner — two at once spoil" >&2
    echo "  each other). Let it finish." >&2
    exit 2
fi

# -- The tests --
# With the paths of the game, or most of them would skip.
if [ -f .opensupcom.env ]; then
    set -a
    # shellcheck disable=SC1091
    source ./.opensupcom.env
    set +a
fi

echo "run_suite: build=$ABS_BUILD log=$LOG_FILE"
if [ "${#CTEST_ARGS[@]}" -eq 0 ]; then
    ctest --test-dir "$ABS_BUILD" > "$LOG_FILE" 2>&1
else
    ctest --test-dir "$ABS_BUILD" "${CTEST_ARGS[@]}" > "$LOG_FILE" 2>&1
fi
CTEST_RC=$?
echo "run_suite: ctest exit $CTEST_RC; console log captured at $LOG_FILE"

if [ "$NO_CENSUS" = "1" ]; then
    exit "$CTEST_RC"
fi

# -- What was skipped --
CENSUS_RC=0
python3 tools/skip_census.py --check --log "$LOG_FILE" --build-dir "$ABS_BUILD"
CENSUS_RC=$?

if [ "$CTEST_RC" -ne 0 ]; then
    exit "$CTEST_RC"
fi
exit "$CENSUS_RC"
