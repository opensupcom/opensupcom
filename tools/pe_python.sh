#!/usr/bin/env bash
# The Python that has capstone and pefile (.analysis/venv), looked for when a test runs and not
# when the build is configured. In this checkout or in one above it, because a worktree has none
# of its own.
# Usage: pe_python.sh <script.py> [args...]
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

have_deps() {
    "$1" -c 'import capstone, pefile' >/dev/null 2>&1
}

interp=""
if [ -n "${OSC_PE_PYTHON:-}" ] && [ -x "${OSC_PE_PYTHON}" ] \
       && have_deps "${OSC_PE_PYTHON}"; then
    interp="${OSC_PE_PYTHON}"
fi

if [ -z "$interp" ]; then
    dir="$(dirname "$here")"
    for _ in 1 2 3 4 5 6; do
        for cand in "$dir/.analysis/venv/bin/python3" "$dir/.venv-audit/bin/python"; do
            if [ -z "$interp" ] && [ -x "$cand" ] && have_deps "$cand"; then
                interp="$cand"
            fi
        done
        [ -n "$interp" ] && break
        parent="$(dirname "$dir")"
        [ "$parent" = "$dir" ] && break
        dir="$parent"
    done
fi

# Without one it is the ordinary Python, and the tool itself says that it has to skip.
exec "${interp:-${OSC_PYTHON:-python3}}" "$@"
