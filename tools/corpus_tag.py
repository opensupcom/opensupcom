#!/usr/bin/env python3
"""Which version of FAF's files is mounted. Some tests are held against numbers that depend on
them, so these are kept for each version. The name is `GameVersion` in the folder's
fa_path.lua, or else the size of gamedata/units.nx2; an unknown one is "unknown", for which
there are no numbers, so the test fails and says so.
"""
import os
import pathlib
import re


def faf_corpus_tag(root: "str | pathlib.Path | None" = None) -> str:
    if root is None:
        root = os.environ.get("OSC_FAF_PATH", "")
    root = pathlib.Path(root) if root else None
    if root is None or not root.exists():
        return "unknown"
    fa_path = root / "fa_path.lua"
    if fa_path.exists():
        m = re.search(r'GameVersion\s*=\s*"([^"]+)"',
                      fa_path.read_text(errors="replace", encoding="utf-8"))
        if m:
            return m.group(1)
    nx2 = root / "gamedata" / "units.nx2"
    if nx2.exists():
        return f"nx2-{nx2.stat().st_size}"
    return "unknown"


def corpus_key(prefix: str = "faf") -> str:
    """The key for it, such as `faf@3836`."""
    return f"{prefix}@{faf_corpus_tag()}"


def resolve_per_corpus(contract: dict, field: str = "expected_signature"):
    """(value, key). The numbers are one value for all or a table by key. A table without this
    key is an error, because another version's numbers would say nothing.
    """
    value = contract.get(field)
    if isinstance(value, str):
        return value, "(single)"
    if not isinstance(value, dict):
        raise ValueError(f"{field} is neither a string nor a per-corpus table")
    key = corpus_key()
    if key not in value:
        raise KeyError(
            f"{field} has no entry for the mounted corpus {key!r} "
            f"(it has: {', '.join(sorted(value)) or 'nothing'}). Re-capture "
            f"with OSC_FAF_PATH pointed at this tree.")
    return value[key], key


if __name__ == "__main__":
    print(corpus_key())
