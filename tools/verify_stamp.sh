#!/usr/bin/env bash
# Says whether a program was built from the commit that is checked out. Run it
# before a playtest: results of an old program look like results.
#
# Usage: tools/verify_stamp.sh [path-to-program]
#
# Exit code 0: it is this commit. 1: another one. 2: cannot tell.
set -u
BIN="${1:-build-rel/opensupcom}"
cd "$(dirname "$0")/.." || exit 2

if [ ! -x "$BIN" ]; then
    echo "verify_stamp: no program at $BIN" >&2
    exit 2
fi

NAME='[0-9a-f]{40}(-dirty)?'
HEADER="$(mktemp -t osc-stamp.XXXXXX)" || exit 2
trap 'rm -f "$HEADER"' EXIT
cmake -DSRC_DIR=. -DOUT_FILE="$HEADER" -P src/core/git_stamp.cmake || exit 2
want="$(LC_ALL=C command grep -oE "$NAME" "$HEADER")"
if [ -z "$want" ]; then
    echo "verify_stamp: git does not say which commit this is" >&2
    exit 2
fi

# Read out of the file, not from a run: without arguments the program is the game,
# and starting it opens a window and a new log. src/core/log.cpp has the words.
got="$(LC_ALL=C command grep -aoE "build $NAME" "$BIN" | head -n 1)"
got="${got#build }"
if [ -z "$got" ]; then
    echo "verify_stamp: could not read a stamp out of $BIN" >&2
    exit 2
fi

if [ "${got%-dirty}" != "${want%-dirty}" ]; then
    echo "verify_stamp: STALE" >&2
    echo "  checked out:  $want" >&2
    echo "  program says: $got" >&2
    echo "  Build again; results of this program say nothing about this commit." >&2
    exit 1
fi

# An edit that is not staged reaches the stamp one build late, so "-dirty" on one
# side only is no proof of another commit.
case "$got $want" in
    *-dirty*)
        echo "verify_stamp: OK ($got), but files were changed after the commit:"
        echo "  good for a quick run here, not for a result to report." ;;
    *) echo "verify_stamp: OK, built from $got, which is checked out." ;;
esac
