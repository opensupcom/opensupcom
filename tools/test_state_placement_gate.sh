#!/usr/bin/env bash
# tools/state_placement_audit.py --check finds a function that is in the wrong Lua state. On
# copies, so nothing in git is changed.
# Run: bash tools/test_state_placement_gate.sh
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$REPO_ROOT"

DUMP="tools/live_bindings.tsv"
TMP_DUMP="$(mktemp /tmp/live_bindings_XXXXXX.tsv)"
trap 'rm -f "$TMP_DUMP"' EXIT

if [ ! -f "$DUMP" ]; then
    echo "SKIP: $DUMP not found (regenerate with:"
    echo "  python3 tools/state_placement_audit.py --regenerate)"
    exit 77
fi

# --- 1. One of the simulation is in the interface ---
cp "$DUMP" "$TMP_DUMP"
echo "user	global	CheatsEnabled	function" >> "$TMP_DUMP"

echo "=== Test 1: wrong-state injection (CheatsEnabled → user) ==="
if python3 tools/state_placement_audit.py --dump "$TMP_DUMP" --check 2>&1; then
    echo "FAIL: gate did NOT catch the wrong-state injection"
    exit 1
else
    echo "PASS: gate caught the wrong-state injection (exit $?)"
fi

# --- 2. One of the interface is in both ---
cp "$DUMP" "$TMP_DUMP"
echo "sim	global	FlushEvents	function" >> "$TMP_DUMP"

echo ""
echo "=== Test 2: both-extra injection (FlushEvents → sim) ==="
if python3 tools/state_placement_audit.py --dump "$TMP_DUMP" --check 2>&1; then
    echo "FAIL: gate did NOT catch the both-extra injection"
    exit 1
else
    echo "PASS: gate caught the both-extra injection (exit $?)"
fi

# --- 3. Without a change it passes ---
echo ""
echo "=== Test 3: clean dump passes (negative control) ==="
if python3 tools/state_placement_audit.py --dump "$DUMP" --check 2>&1; then
    echo "PASS: clean dump passes"
else
    echo "FAIL: clean dump failed (baseline is wrong?)"
    exit 1
fi

# --- 4. A list that is not from a running program is refused ---
cp "$DUMP" "$TMP_DUMP"
grep -v '^#' "$DUMP" > "$TMP_DUMP"

echo ""
echo "=== Test 4: headerless (replayed-style) dump is refused ==="
if python3 tools/state_placement_audit.py --dump "$TMP_DUMP" --check 2>&1; then
    echo "FAIL: audit accepted a dump with no provenance banner"
    exit 1
else
    echo "PASS: audit refused the headerless dump"
fi

# --- 5. So is one from a run without a map ---
# Without a simulation, many functions would seem to be missing.
sed 's/^# states-built=.*/# states-built=user/' "$DUMP" > "$TMP_DUMP"

echo ""
echo "=== Test 5: front-end-only capture (states-built=user) is refused ==="
if python3 tools/state_placement_audit.py --dump "$TMP_DUMP" --check 2>&1; then
    echo "FAIL: audit accepted a capture that never built the sim state"
    exit 1
else
    echo "PASS: audit refused the front-end-only capture"
fi

echo ""
echo "All gate tests passed."
