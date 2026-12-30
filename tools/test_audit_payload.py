#!/usr/bin/env python3
"""Fixtures for packaging/audit_payload.py: a small app that is complete, and the same one with
a licence missing, empty, or nobody's.
    python3 tools/test_audit_payload.py
"""
import pathlib
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "packaging"))
import audit_payload as audit  # noqa: E402

LICENCES = "Contents/Resources/LICENSES/"
ZLIB, THEIRS = LICENCES + "third-party/zlib.txt", LICENCES + "MIT-upstream.txt"
FILES = {
    **{path: "x" for path in audit.PACKAGING_ALLOWLIST},
    "Contents/Resources/NOTICE": "It is in LICENSES/MIT-upstream.txt, unchanged.",
    "Contents/Resources/THIRD_PARTY_NOTICES.md": "| zlib | [zlib](LICENSES/third-party/zlib.txt) |",
    "Contents/Resources/bootstrap/bootstrap.manifest": "version 1\nlua lua/a.lua\n",
    "Contents/Resources/bootstrap/lua/a.lua": "x",
    "Contents/Frameworks/libvulkan.1.4.1.dylib": "x",
    ZLIB: "the text", THEIRS: "the text",
}
failed = count = 0


def check(name, change, missing=(), unexpected=(), forbidden=()):
    """`change` is laid over FILES; None takes a file away."""
    global failed, count
    count += 1
    with tempfile.TemporaryDirectory() as work:
        app = pathlib.Path(work).resolve() / "a.app"
        for path, text in {**FILES, **change}.items():
            if text is not None:
                (app / path).parent.mkdir(parents=True, exist_ok=True)
                (app / path).write_text(text, encoding="utf-8")
        r = audit.classify(app)
    got = (r.missing_from_bundle, r.unexpected, [path for path, _why in r.forbidden])
    want = (list(missing), list(unexpected), list(forbidden))
    if got != want or r.ok != (not any(want)):
        failed += 1
        print("FAILED %s: %s, not %s" % (name, got, want))


check("a complete app", {})
check("a signed app", {audit.SIGNATURE: "x"})
check("a signed app with Apple's ticket", {audit.SIGNATURE: "x", audit.TICKET: "x"})
check("without a library's licence", {ZLIB: None}, missing=[ZLIB])
check("without the licence of the first author", {THEIRS: None}, missing=[THEIRS])
check("an empty licence", {ZLIB: ""}, missing=[ZLIB + " (empty)"])
check("a text no notice names", {LICENCES + "notes.txt": "x"}, unexpected=[LICENCES + "notes.txt"])
check("notices that name nothing",
      {"Contents/Resources/NOTICE": "", "Contents/Resources/THIRD_PARTY_NOTICES.md": ""},
      missing=["Contents/Resources/THIRD_PARTY_NOTICES.md with the licences it names"],
      unexpected=[THEIRS, ZLIB])
check("a manifest from an earlier build among the libraries",
      {"Contents/Frameworks/MoltenVK_icd.json": "x"},
      unexpected=["Contents/Frameworks/MoltenVK_icd.json"])
check("a font nobody listed", {"Contents/Resources/bootstrap/a.ttf": "x"},
      forbidden=["Contents/Resources/bootstrap/a.ttf"])

# The tree itself: what the notices name is there, and the other way round.
count += 1
named = set()
for notice in ("NOTICE", "THIRD_PARTY_NOTICES.md"):
    named |= audit.licences_in((REPO / notice).read_text(encoding="utf-8"))
there = {p.relative_to(REPO).as_posix() for p in (REPO / "LICENSES").rglob("*.txt")}
if named != there:
    failed += 1
    print("FAILED the notices and LICENSES/ differ: %s" % sorted(named ^ there))

print("%d of %d passed" % (count - failed, count))
sys.exit(1 if failed else 0)
