"""Where a test puts its pictures and logs, and when they are deleted.
    folder = capture_dirs.new_dir("pan-", args.output)      # instead of mkdtemp
    ...
    if __name__ == "__main__":
        raise SystemExit(capture_dirs.run(main))
All folders of a run are in one, below --output or else below
<temp>/opensupcom-captures/<tool>. If the test passes it is deleted. Otherwise it stays, and
its place is printed. Of older ones only the newest few (KEEP) are left, and never one whose
process still runs. OSC_KEEP_CAPTURES=1 keeps everything.
"""
from __future__ import annotations

from collections.abc import Callable
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile
import time

KEEP = 2
SKIP = 77
# What the program says when it was to save a picture and has nothing to draw in (src/main.cpp).
NO_WINDOW = "[capture] no window, so no frame to save"
_SESSION = re.compile(r"session-\d{8}T\d{6}-(\d+)")

_running = False
_sessions: dict[Path, Path] = {}


def _keep_all() -> bool:
    return os.environ.get("OSC_KEEP_CAPTURES", "") not in ("", "0")


def _alive_on_windows(pid: int) -> bool:
    """When in doubt yes: a folder too many costs nothing, and a wrong one is a running test's."""
    import ctypes
    synchronize, no_such_process = 0x00100000, 87
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.OpenProcess.restype = ctypes.c_void_p  # or a handle is cut to 32 bits
    kernel.WaitForSingleObject.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    kernel.WaitForSingleObject.restype = ctypes.c_uint32
    kernel.CloseHandle.argtypes = [ctypes.c_void_p]
    handle = kernel.OpenProcess(synchronize, False, pid)
    if not handle:
        return ctypes.get_last_error() != no_such_process
    try:
        # 0 is a process that has ended while somebody still holds a handle to it.
        return kernel.WaitForSingleObject(handle, 0) != 0
    finally:
        kernel.CloseHandle(handle)


def _alive(pid: int) -> bool:
    if os.name == "nt":     # signal 0 is Ctrl-C there
        return _alive_on_windows(pid)
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    return True


def _delete(folder: Path) -> None:
    # The test has its result all the same, but it says so, or the disk would fill up unseen.
    try:
        shutil.rmtree(folder)
    except OSError as error:
        print(f"captures: could not delete {folder}: {error}", file=sys.stderr)


def _prune(root: Path) -> None:
    finished = []
    for entry in root.iterdir():
        match = _SESSION.fullmatch(entry.name)
        if match and entry.is_dir() and not _alive(int(match.group(1))):
            finished.append(entry)
    finished.sort(key=lambda entry: entry.stat().st_mtime_ns)
    for old in finished[:-KEEP]:
        _delete(old)


def new_dir(prefix: str, root: Path | None = None) -> Path:
    """A new folder for one run of the program."""
    if not _running:
        raise RuntimeError("capture_dirs.new_dir needs capture_dirs.run(main); "
                           "without it nothing deletes the folder")
    if root is None:
        root = (Path(tempfile.gettempdir()) / "opensupcom-captures" /
                Path(sys.argv[0]).stem)
    root = Path(root).resolve()
    if root not in _sessions:
        root.mkdir(parents=True, exist_ok=True)
        if not _keep_all():
            _prune(root)
        stamp = time.strftime("%Y%m%dT%H%M%S", time.gmtime())
        session = root / f"session-{stamp}-{os.getpid()}"
        session.mkdir()
        _sessions[root] = session
    return Path(tempfile.mkdtemp(prefix=prefix, dir=_sessions[root]))


def _had_no_window() -> bool:
    """Whether a log of this run has that sentence."""
    return any(NO_WINDOW in log.read_text(encoding="utf-8", errors="replace")
               for session in _sessions.values() for log in session.rglob("*.log"))


def run(main: Callable[[], object]) -> object:
    """Runs a test's main() and then deletes or keeps its folders. A test that fails because the
    program could not draw on this computer is skipped; any other failure stays one.
    """
    global _running
    _running = True
    passed = False
    try:
        try:
            status = main()
        except (Exception, SystemExit) as fault:
            code = fault.code if isinstance(fault, SystemExit) else 1
            if code in (0, None, SKIP) or not _had_no_window():
                raise
            status = SKIP
        if status not in (0, None, SKIP) and _had_no_window():
            status = SKIP
        if status == SKIP and _had_no_window():
            print("no window to draw in on this computer: SKIPPED, not passed", flush=True)
        passed = not status
        return status
    except SystemExit as stop:
        passed = not stop.code
        raise
    finally:
        _running = False
        for session in _sessions.values():
            if passed and not _keep_all():
                print("captures deleted after a pass; OSC_KEEP_CAPTURES=1 "
                      "keeps them", flush=True)
                _delete(session)
            else:
                print(f"captures kept: {session}", flush=True)
        _sessions.clear()
