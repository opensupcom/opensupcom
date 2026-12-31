#!/usr/bin/env python3
"""Whether a finished OpenSupcom.app runs on another Mac than the one that built it:
  every library that it needs is in the app or in macOS
  nothing in it asks for a newer macOS than Info.plist does, and all of it is for Apple Silicon
  only programs are where codesign expects programs, and none are anywhere else
  the driver's manifest names a library in the app
  no path of the computer that built it is in any file
The app that ./build.sh makes fails at the paths, which its debugger needs; release_macos.sh
takes them out. What belongs into the app at all is for audit_payload.py.
    python3 packaging/check_app.py <OpenSupcom.app> [--version 0.1.1]
Exit codes: 0 fine, 1 not fine, 2 no app.
"""
import argparse
import json
import os
import pathlib
import plistlib
import re
import subprocess
import sys

ARCHITECTURE = "arm64"
MACH_O = {b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf"}
CODE_FOLDERS = ("Contents/MacOS", "Contents/Frameworks")
SYSTEM = ("/usr/lib/", "/System/Library/")
LOADS = ("LC_LOAD_DYLIB", "LC_LOAD_WEAK_DYLIB", "LC_REEXPORT_DYLIB")
# Somebody's home folder. Who built MoltenVK does not matter, but no file of theirs has one.
HOME = re.compile(rb"/(?:Users|home)/[\w.-]+/[^\0\n\"']*")


def numbers(version):
    return tuple(int(n) for n in version.split("."))


def tool(*command):
    return subprocess.run(command, check=True, capture_output=True, text=True).stdout


def load_commands(file):
    """The minimum system, the libraries and the folders to look for them, out of `otool -l`."""
    system, libraries, folders, command = "", [], [], ""
    for line in tool("otool", "-l", file).splitlines():
        word, _, rest = line.strip().partition(" ")
        if word == "cmd":
            command = rest
        elif word in ("minos", "version") and command in ("LC_BUILD_VERSION", "LC_VERSION_MIN_MACOSX"):
            system = system or rest
        elif word == "name" and command in LOADS:
            libraries.append(rest.rpartition(" (offset")[0])
        elif word == "path" and command == "LC_RPATH":
            folders.append(rest.rpartition(" (offset")[0])
    return system, libraries, folders


def check(app, version=None):
    """What is wrong with the app, one line for each."""
    wrong = []
    info = plistlib.loads((app / "Contents/Info.plist").read_bytes())
    oldest = info.get("LSMinimumSystemVersion", "")
    if not oldest:
        wrong.append("Info.plist does not say for which macOS it is (LSMinimumSystemVersion)")
    if version and info.get("CFBundleShortVersionString") != version:
        wrong.append(f"Info.plist says version {info.get('CFBundleShortVersionString')}, not {version}")

    if not (str(info.get("LSApplicationCategoryType", "")).endswith("games") and info.get("LSSupportsGameMode")):
        wrong.append("Info.plist does not say that it is a game, so macOS has no Game Mode for it")

    macos = app / "Contents/MacOS"
    for file in sorted(p for p in app.rglob("*") if p.is_file()):
        name = file.relative_to(app).as_posix()
        content = file.read_bytes()
        for path in sorted({m.group().decode("utf-8", "replace") for m in HOME.finditer(content)})[:5]:
            wrong.append(f"{name} has a path of the computer that built it: {path}")
        is_code = content[:4] in MACH_O
        if is_code != name.startswith(CODE_FOLDERS):
            wrong.append(f"{name} is {'a program outside of' if is_code else 'no program, but in'} "
                         f"{' and '.join(CODE_FOLDERS)}")
        if not is_code:
            continue

        architectures = tool("lipo", "-archs", file).split()
        if architectures != [ARCHITECTURE]:
            wrong.append(f"{name} is for {' '.join(architectures)}, not for {ARCHITECTURE} alone")
        system, libraries, folders = load_commands(file)
        if not system or (oldest and numbers(system) > numbers(oldest)):
            wrong.append(f"{name} needs macOS {system or '?'}, and Info.plist says {oldest or 'nothing'}")

        def inside(path):
            path = path.replace("@executable_path", str(macos)).replace("@loader_path", str(file.parent))
            return pathlib.Path(os.path.normpath(path))

        for folder in folders:
            if not inside(folder).is_relative_to(app):
                wrong.append(f"{name} looks for libraries in {folder}, outside of the app")
        for library in libraries:
            if library.startswith(SYSTEM):
                continue
            tried = [library] if not library.startswith("@rpath/") else \
                [folder + library[len("@rpath"):] for folder in folders]
            if not any(inside(p).is_relative_to(app) and inside(p).is_file() for p in tried):
                wrong.append(f"{name} needs {library}, which is neither in the app nor in macOS")

    manifest = app / "Contents/Resources/vulkan/icd.d/MoltenVK_icd.json"
    if not manifest.is_file():
        wrong.append("the manifest of the graphics driver is missing")
    else:
        library = json.loads(manifest.read_text(encoding="utf-8"))["ICD"]["library_path"]
        driver = pathlib.Path(os.path.normpath(manifest.parent / library))
        if not driver.is_relative_to(app) or not driver.is_file():
            wrong.append(f"the graphics driver's manifest names {library}, which is not in the app")
    return wrong


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    parser.add_argument("app", type=pathlib.Path)
    parser.add_argument("--version", help="the version that Info.plist has to say")
    args = parser.parse_args()
    app = args.app.resolve()
    if not (app / "Contents/Info.plist").is_file():
        print(f"check-app: no app at {args.app}", file=sys.stderr)
        return 2
    wrong = check(app, args.version)
    for line in wrong:
        print(f"  WRONG: {line}")
    print(f"check-app: {app.name} {'FAIL, %d things' % len(wrong) if wrong else 'PASS'}")
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
