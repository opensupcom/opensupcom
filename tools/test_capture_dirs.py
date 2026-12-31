#!/usr/bin/env python3
"""Folders with pictures are deleted when a test passes and do not pile up when it fails. Each
case is a process of its own, because its exit code decides. The last two read the
Python files in tools/ and tests/, without folders in them, so that a new one uses these folders as well.
"""
from __future__ import annotations

import ast
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

import capture_dirs

TOOLS = Path(__file__).resolve().parent
GATE = """
import sys
from pathlib import Path
import capture_dirs
def main():
    for prefix in ("on-", "off-"):
        folder = capture_dirs.new_dir(prefix, Path(sys.argv[1]))
        (folder / "frame_1.png").write_bytes(b"x" * 1000)
    ENDING
raise SystemExit(capture_dirs.run(main))
"""
# These write into a folder that somebody else names and empties. profile_game.py is no test,
# and its folders are compared afterwards.
CALLER_OWNS_FOLDER = {"check_lobby_world_pair.py", "compatibility_baseline.py",
                      "memory_run.py", "profile_game.py"}


class Settling(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory(prefix="capture-dirs-test-")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve() / "gate-output"

    def gate(self, ending: str, **env: str) -> subprocess.CompletedProcess[str]:
        environment = {k: v for k, v in os.environ.items()
                       if k != "OSC_KEEP_CAPTURES"}
        return subprocess.run(
            [sys.executable, "-c", GATE.replace("ENDING", ending),
             str(self.root)],
            cwd=TOOLS, env={**environment, **env}, capture_output=True,
            text=True, timeout=60)

    def sessions(self) -> list[Path]:
        return sorted(self.root.iterdir())

    def test_pass_leaves_nothing(self) -> None:
        for ending in ("return 0", "return None", "raise SystemExit(0)"):
            result = self.gate(ending)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(self.sessions(), [], ending)

    def test_anything_else_keeps_and_names_the_folder(self) -> None:
        for ending, code in (("return 1", 1), ("raise SystemExit(77)", 77),
                             ("raise SystemExit('gate: FAIL')", 1),
                             ("raise RuntimeError('boom')", 1)):
            before = set(self.sessions()) if self.root.exists() else set()
            result = self.gate(ending)
            self.assertEqual(result.returncode, code, ending)
            new = [s for s in self.sessions() if s not in before]
            self.assertEqual(len(new), 1, ending)
            self.assertIn(f"captures kept: {new[0]}\n", result.stdout)
            self.assertEqual(len(list(new[0].glob("o*-*/frame_1.png"))), 2)

    def test_without_a_window_it_is_skipped_and_for_no_other_reason(self) -> None:
        said = "(folder / 'run.log').write_text({!r}); {}"
        for ending in ("raise AssertionError('engine failed')", "return 1",
                       "raise SystemExit('gate: FAIL')"):
            result = self.gate(said.format(f"[error] {capture_dirs.NO_WINDOW}\n", ending))
            self.assertEqual(result.returncode, capture_dirs.SKIP, ending)
            self.assertIn("SKIPPED", result.stdout)
            result = self.gate(said.format("[error] the device was lost\n", ending))
            self.assertEqual(result.returncode, 1, ending)
        result = self.gate(said.format(capture_dirs.NO_WINDOW, "return 0"))
        self.assertEqual(result.returncode, 0, "a test that passes has passed")
        # The very words of the program.
        self.assertIn(f'"{capture_dirs.NO_WINDOW}"',
                      (TOOLS.parent / "src/main.cpp").read_text(encoding="utf-8"))

    def test_repeated_failures_are_bounded_and_the_newest_stay(self) -> None:
        kept = []
        for _ in range(capture_dirs.KEEP + 3):
            out = self.gate("return 1").stdout
            kept.append(Path(out.split("captures kept: ")[1].strip()))
        # This run's own as well.
        self.assertEqual(set(self.sessions()), set(kept[-capture_dirs.KEEP - 1:]))

    def test_a_running_gate_is_not_pruned(self) -> None:
        self.root.mkdir()
        # The oldest, but its process is still running.
        running = self.root / f"session-20000101T000000-{os.getpid()}"
        running.mkdir()
        unrelated = self.root / "notes"
        unrelated.mkdir()
        for _ in range(capture_dirs.KEEP + 2):
            self.gate("return 1")
        self.assertTrue(running.is_dir())
        self.assertTrue(unrelated.is_dir())

    def test_a_process_is_alive_until_it_ends(self) -> None:
        child = subprocess.Popen([sys.executable, "-c", "input()"],
                                 stdin=subprocess.PIPE)
        try:
            self.assertTrue(capture_dirs._alive(child.pid))
        finally:
            child.communicate(b"\n", timeout=60)
        # On Windows Popen still holds it, so its number is known and it has ended all the same.
        self.assertFalse(capture_dirs._alive(child.pid))

    def test_variable_keeps_a_pass(self) -> None:
        for _ in range(capture_dirs.KEEP + 3):
            self.assertEqual(
                self.gate("return 0", OSC_KEEP_CAPTURES="1").returncode, 0)
        self.assertEqual(len(self.sessions()), capture_dirs.KEEP + 3)

    def test_new_dir_outside_run_is_refused(self) -> None:
        with self.assertRaises(RuntimeError):
            capture_dirs.new_dir("x-", self.root)
        self.assertFalse(self.root.exists())


class NoBypass(unittest.TestCase):
    def setUp(self) -> None:
        self.names: dict[str, set[str]] = {}
        self.texts: dict[str, set[str]] = {}
        paths = [*TOOLS.glob("*.py"), *(TOOLS.parent / "tests").glob("*.py")]
        self.assertGreater(len(paths), 50)
        for path in paths:
            if path.name == Path(__file__).name:
                continue
            nodes = list(ast.walk(ast.parse(path.read_bytes())))
            self.names[path.name] = {
                n.attr if isinstance(n, ast.Attribute) else n.id
                for n in nodes if isinstance(n, (ast.Attribute, ast.Name))}
            self.texts[path.name] = {
                n.value for n in nodes
                if isinstance(n, ast.Constant) and isinstance(n.value, str)}

    def test_every_capture_gate_uses_the_helper(self) -> None:
        gates = {f for f, t in self.texts.items() if "--capture-dir" in t}
        self.assertGreater(len(gates), 25)
        bypass = {f for f in gates - CALLER_OWNS_FOLDER
                  if "new_dir" not in self.names[f]}
        self.assertEqual(bypass, set(), "use capture_dirs.new_dir and .run")

    def test_every_mkdtemp_has_a_delete(self) -> None:
        leaky = {f for f, n in self.names.items()
                 if "mkdtemp" in n and "rmtree" not in n}
        self.assertEqual(leaky, set(), "use capture_dirs or TemporaryDirectory")


if __name__ == "__main__":
    unittest.main()
