#!/usr/bin/env bash
# tools/live_surface_contract.py finds what no other check does: a function that has changed its
# owner although its name is still there. Each case changes a copy of the list, in a folder of
# its own, and must then fail. The list itself is never written, because other tests read it at
# the same time.
# Run: bash tools/test_live_surface_gate.sh
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$REPO_ROOT"

PYTHON="${OSC_PYTHON:-python3}" # ctest names the one of the build

CONTRACT="refs/live-surface.tsv"

if [ ! -f "$CONTRACT" ] || [ ! -f tools/live_bindings.tsv ]; then
    echo "SKIP: contract or live dump missing (regenerate with:"
    echo "  python3 tools/state_placement_audit.py --regenerate"
    echo "  python3 tools/live_surface_contract.py --update)"
    exit 77
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/live_surface_gate_XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
COPY="$WORK/live-surface.tsv"
CHECK_OUT="$WORK/check.out"

# For the last case. By its content, because it may have changes that are not committed.
CONTRACT_BEFORE="$(cksum <"$CONTRACT")"

reset_copy() { cp "$CONTRACT" "$COPY"; }

# $1: the kind that has to be reported (OWNER, ADDED, REMOVED, ...)
# $2: what this is about
# A failure for another reason does not count.
fail_expected() {
    if "$PYTHON" tools/live_surface_contract.py \
            --contract "$COPY" --check >"$CHECK_OUT" 2>&1; then
        echo "FAIL: gate did NOT catch: $2"
        cat "$CHECK_OUT"
        exit 1
    fi
    if ! grep -qE "^  $1" "$CHECK_OUT"; then
        echo "FAIL: the gate rejected \"$2\" but printed no $1 line — it failed"
        echo "      for some other reason, so this test proves nothing:"
        cat "$CHECK_OUT"
        exit 1
    fi
    echo "PASS: $2"
    grep -E "^  $1" "$CHECK_OUT" | head -2 || true
}

# --- 1. Another owner ---
# WaitSeconds is the script's, by userInit.lua. Here the list says that it is ours.
echo "=== Test 1: ownership flip (WaitSeconds lua -> c) ==="
reset_copy
"$PYTHON" - "$COPY" <<'PY'
import sys
p = sys.argv[1]
s = open(p, encoding="utf-8").read()
new = s.replace("user\tglobal\tWaitSeconds\tfunction\tlua\t",
                "user\tglobal\tWaitSeconds\tfunction\tc\t", 1)
if new == s:
    sys.exit("test bug: no `user global WaitSeconds function lua` row to flip "
             "in {} — the perturbation would have been a no-op and the gate "
             "would have 'passed' by measuring nothing".format(p))
open(p, "w", encoding="utf-8").write(new)
PY
fail_expected OWNER "ownership flip reported as an OWNER change"

# --- 2. One is gone ---
echo ""
echo "=== Test 2: a row vanishes from the live surface ==="
reset_copy
grep -c $'^user\tglobal\tFrontEndData\t' "$COPY" >/dev/null \
    || { echo "FAIL: no FrontEndData row to delete — the perturbation would"
         echo "      be a no-op, so the assertion below would measure nothing"
         exit 1; }
grep -v $'^user\tglobal\tFrontEndData\t' "$COPY" > "$COPY.tmp"
mv "$COPY.tmp" "$COPY"
fail_expected ADDED \
    "a removed row is reported as ADDED (present live, absent from the contract)"

# --- 3. One is new ---
echo ""
echo "=== Test 3: the contract carries a row the live boot does not ==="
reset_copy
printf 'user\tglobal\tZZZ_NotReallyThere\tfunction\tc\tundocumented-native\tinvented for this test\n' >> "$COPY"
fail_expected REMOVED \
    "a contract row with no live counterpart is reported as REMOVED"

# --- 4. The list as it is fits the program ---
echo ""
echo "=== Test 4: the committed contract describes this boot ==="
if "$PYTHON" tools/live_surface_contract.py --check; then
    echo "PASS: clean contract passes"
else
    echo "FAIL: the committed contract does not match the committed live dump."
    echo "      Regenerate both, in this order:"
    echo "        python3 tools/state_placement_audit.py --regenerate"
    echo "        python3 tools/live_surface_contract.py --update"
    exit 1
fi

# --- 5. A list that is not from a running program is refused ---
echo ""
echo "=== Test 5: a replayed (headerless) dump is refused ==="
TMPDUMP="$WORK/replayed.tsv"
grep -v '^#' tools/live_bindings.tsv > "$TMPDUMP"
if "$PYTHON" tools/live_surface_contract.py --dump "$TMPDUMP" --check >"$CHECK_OUT" 2>&1; then
    echo "FAIL: accepted a dump with no provenance banner"
    exit 1
fi
if ! grep -q "is not a live binding dump" "$CHECK_OUT"; then
    echo "FAIL: it ended for some other reason, so this test proves nothing:"
    cat "$CHECK_OUT"
    exit 1
fi
echo "PASS: refused the headerless dump"

# --- 6. The list itself has not been written ---
echo ""
echo "=== Test 6: refs/live-surface.tsv was never written ==="
CONTRACT_AFTER="$(cksum <"$CONTRACT")"
if [ "$CONTRACT_BEFORE" != "$CONTRACT_AFTER" ]; then
    echo "FAIL: $CONTRACT changed while this gate ran"
    echo "      ($CONTRACT_BEFORE -> $CONTRACT_AFTER)."
    echo "      It must only ever perturb the copy in its private temp dir — a"
    echo "      tracked file is shared with every other ctest job."
    exit 1
fi
echo "PASS: the tracked contract is byte-identical to what this gate found"

echo ""
echo "All live-surface gate tests passed."
