#!/usr/bin/env bash
# The Python that has libclang, looked for when a test runs and not when the build is
# configured, so that one that is installed later is found. In this checkout or in one above it,
# because a worktree has none of its own.
# Usage: audit_python.sh <script.py> [args...]
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
dir="$(dirname "$here")"
interp=""
for _ in 1 2 3 4 5 6; do
    if [ -x "$dir/.venv-audit/bin/python" ]; then
        interp="$dir/.venv-audit/bin/python"
        break
    fi
    parent="$(dirname "$dir")"
    [ "$parent" = "$dir" ] && break
    dir="$parent"
done

if [ -z "$interp" ]; then
    # Without one it is the ordinary Python, and the tool itself says that it has to skip.
    interp="${OSC_PYTHON:-python3}"
fi

exec "$interp" "$@"
