"""Where the reference tables are, for the tools that read them.
  refs/         names of the game's and of FAF's engine functions. Git has it, so no help text, no address and no description of theirs may be in it.
  refs/local/   the same tables with those columns, made from your own copy of the game. Git ignores it.
A tool that writes a file git has must read the table with public(), or the texts come back
through that file. tools/check_refs.py looks for them.
"""
import os

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REFS = os.path.join(REPO, "refs")


def public(name, refs=REFS):
    return os.path.join(refs, name)


def full(name, refs=REFS):
    """The one in refs/local/ if it was made, otherwise the one in refs/."""
    mine = os.path.join(refs, "local", name)
    return mine if os.path.exists(mine) else public(name, refs)


def for_writing(name, refs=REFS):
    """The place in refs/local/, with its folder."""
    path = os.path.join(refs, "local", name)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    return path
