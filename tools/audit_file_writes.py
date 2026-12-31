#!/usr/bin/env python3
"""OpenSupcom reads the folders of the game and of FAF, and changes files only in its own. So every place in the source
that can write, delete or rename something, or start another program, is listed in tests/data/file-writes.tsv with where
that goes.

    python3 tools/audit_file_writes.py            what there is
    python3 tools/audit_file_writes.py --check    red if a file has more or fewer of them than the list says

After a change look at where the new place writes. Only a folder of ours, or what a player asks for on the command line or
in a dialog, is allowed. Then change its line: file, call, how often, where it goes.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
LIST = ROOT / "tests/data/file-writes.tsv"
ENDINGS = (".cpp", ".hpp", ".mm", ".c", ".h")

COMMENTS = re.compile(r'//[^\n]*|/\*.*?\*/|("(?:\\.|[^"\\\n])*")', re.S)
NAMESPACE = r"(?:(?:\bstd::)?(?:\bfilesystem|\bfs)::|\bstd::|(?<![\w:])::|(?<![\w:.>]))"
FILES = r"(?:(?:\bstd::)?(?:\bfilesystem|\bfs)::)"
CALLS = (
    ("ofstream", r"\bstd::(?:basic_)?(?:o|w?o|)fstream\b"),
    ("fopen", rf'{NAMESPACE}_?w?f(?:re)?open\s*\((?=[^;]*?(?:"[rwab+t]*[wa+][rwab+t]*"|\bmode\b))'),
    ("open", r"(?<![\w:])::open\s*\((?=[^;]*\bO_(?:WRONLY|RDWR|CREAT))"),
    ("CreateFile", r"\bCreateFile[AW]?\s*\((?=[^;]*\bGENERIC_WRITE)"),
    ("remove", rf"{FILES}remove(?:_all)?\s*\(|(?:\bstd|(?<![\w:]))::remove\s*\("),
    ("remove", r"\b(?:_?w?unlink|_?rmdir|DeleteFile[AW]?|RemoveDirectory[AW]?)\s*\("),
    ("rename", rf"{NAMESPACE}rename\s*\(|\b(?:MoveFile|ReplaceFile)\w*\s*\("),
    ("copy", rf"{FILES}copy(?:_file|_symlink)?\s*\(|\bCopyFile\w*\s*\("),
    ("make a folder", rf"{FILES}create_director(?:y|ies)\s*\(|\b(?:mkdir|CreateDirectory[AW]?)\s*\("),
    ("make a link", rf"{FILES}create_(?:directory_)?(?:symlink|hard_link)\s*\("),
    ("change a file", rf"{FILES}(?:resize_file|permissions)\s*\(|{FILES}last_write_time\s*\([^;]*,[^;]*,"),
    ("temporary file", r"\b(?:mkstemps?|mkdtemp|tmpfile|tmpnam)\s*\("),
    ("log file", r"\bfile_helper\s+\w+_?;|\b(?:basic|rotating|daily)_file_sink\w*"),
    ("trash", r"\b(?:trashItemAtURL|recycleURLs|SHFileOperation\w*)\b"),
    ("Foundation", r"\b(?:writeToFile|writeToURL|createFileAtPath|removeItemAt\w+|moveItemAt\w+|copyItemAt\w+)\b"),
    ("start a program", rf"\b(?:posix_spawnp?|execv\w*|popen|CreateProcess[AW]?|ShellExecute\w*)\s*\(|{NAMESPACE}system\s*\("),
)


def arguments(code, at):
    """How many arguments the call has whose bracket was opened just before `at`."""
    depth, n = 1, 1
    for c in code[at:]:
        depth += (c in "([{") - (c in ")]}")
        n += c == "," and depth == 1
        if depth == 0:
            break
    return n


def findings(text):
    """How often each kind of call stands there, comments left out."""
    code = COMMENTS.sub(lambda m: m[1] or " ", text)
    counts = {}
    for name, pattern in CALLS:
        for m in re.finditer(pattern, code):
            if m[0].startswith("std::remove") and arguments(code, m.end()) > 1:
                continue  # the one of <algorithm>
            counts[name] = counts.get(name, 0) + 1
    return counts


def found():
    all_of = {}
    for path in sorted((ROOT / "src").rglob("*")):
        if path.suffix in ENDINGS:
            for call, n in findings(path.read_text(encoding="utf-8", errors="replace")).items():
                all_of[path.relative_to(ROOT).as_posix(), call] = n
    return all_of


def listed():
    rows = {}
    for number, line in enumerate(LIST.read_text(encoding="utf-8").splitlines(), 1):
        if line.startswith("#") or not line.strip():
            continue
        fields = line.split("\t")
        if len(fields) != 4 or not fields[2].isdigit() or not fields[3].strip():
            sys.exit(f"FAIL: {LIST.name}:{number} is not: file, call, how often, where it goes")
        rows[fields[0], fields[1]] = int(fields[2]), fields[3]
    return rows


def main():
    here, known = found(), listed()
    wrong = 0
    for (file, call), n in here.items():
        times, where = known.get((file, call), (0, "?"))
        if times != n:
            wrong += 1
            print(f"{file}: {call}, {n} time(s), and the list says {times}")
        elif "--check" not in sys.argv:
            print(f"{file}: {call} ({n}): {where}")
    for file, call in known.keys() - here.keys():
        wrong += 1
        print(f"{file}: {call} is in the list and not in the source")
    print(f"{'FAIL' if wrong else 'PASS'}: {sum(here.values())} places in {len({f for f, _ in here})} files can change a file"
          + (f"; {wrong} of the list are not right. Where do they write? See the head of this tool" if wrong else ", all in the list"))
    return 1 if wrong and "--check" in sys.argv else 0


if __name__ == "__main__":
    sys.exit(main())
