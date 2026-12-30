#!/usr/bin/env bash
# tools/state_placement_audit.py --check finds a function that is in the wrong Lua state. On
# copies, so nothing in git is changed.
# Run: bash tools/test_state_placement_gate.sh
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$REPO_ROOT"

PYTHON="${OSC_PYTHON:-python3}" # ctest names the one of the build

DUMP="tools/live_bindings.tsv"
TMP_DUMP="$(mktemp /tmp/live_bindings_XXXXXX.tsv)"
trap 'rm -f "$TMP_DUMP"' EXIT

if [ ! -f "$DUMP" ]; then
    echo "SKIP: $DUMP not found (regenerate with:"
    echo "  python3 tools/state_placement_audit.py --regenerate)"
    exit 77
fi

# $1: words that have to be in the answer
# $2: what this is about
# It has to end with exit code 1 and say why. Any other failure proves nothing, also that of a
# Python that is not there.
fail_expected() {
    local out rc=0
    out="$("$PYTHON" tools/state_placement_audit.py --dump "$TMP_DUMP" --check 2>&1)" || rc=$?
    if [ "$rc" != 1 ] || [[ "$out" != *"$1"* ]]; then
        echo "FAIL, this did not happen: $2. Exit code $rc, not 1, or not \"$1\":"
        echo "$out"
        exit 1
    fi
    echo "PASS: $2"
}

# --- 1. One of the simulation is in the interface instead ---
grep -q $'^sim\tglobal\tCheatsEnabled\t' "$DUMP" \
    || { echo "FAIL: no row of CheatsEnabled to move, so this would test nothing"; exit 1; }
sed $'s/^sim\tglobal\tCheatsEnabled\t/user\tglobal\tCheatsEnabled\t/' "$DUMP" > "$TMP_DUMP"

echo "=== Test 1: wrong-state injection (CheatsEnabled → user) ==="
fail_expected "wrong_state_globals: " "gate caught the wrong-state injection"

# --- 2. One of the interface is in both ---
cp "$DUMP" "$TMP_DUMP"
echo "sim	global	FlushEvents	function" >> "$TMP_DUMP"

echo ""
echo "=== Test 2: both-extra injection (FlushEvents → sim) ==="
fail_expected "both_extra_globals: " "gate caught the both-extra injection"

# --- 3. Without a change it passes ---
echo ""
echo "=== Test 3: clean dump passes (negative control) ==="
if "$PYTHON" tools/state_placement_audit.py --dump "$DUMP" --check 2>&1; then
    echo "PASS: clean dump passes"
else
    echo "FAIL: clean dump failed (baseline is wrong?)"
    exit 1
fi

# --- 4. A list that is not from a running program is refused ---
grep -v '^#' "$DUMP" > "$TMP_DUMP"

echo ""
echo "=== Test 4: headerless (replayed-style) dump is refused ==="
fail_expected "is not a live binding dump" "audit refused the headerless dump"

# --- 5. So is one from a run without a map ---
# Without a simulation, many functions would seem to be missing.
sed 's/^# states-built=.*/# states-built=user/' "$DUMP" > "$TMP_DUMP"

echo ""
echo "=== Test 5: front-end-only capture (states-built=user) is refused ==="
fail_expected "states-built='user'" "audit refused the front-end-only capture"

echo ""
echo "All gate tests passed."
