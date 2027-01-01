#!/usr/bin/env python3
"""Fixtures for packaging/check_app.py: a small app that runs anywhere, made with Apple's compiler,
and the same one with each of the faults.
    python3 tools/test_check_app.py
Exit codes: 0 passed, 1 failed, 77 if this is no Mac.
"""
import pathlib
import plistlib
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "packaging"))
import check_app  # noqa: E402

if sys.platform != "darwin":
    print("no Mac, no app")
    sys.exit(77)

MANIFEST = "Contents/Resources/vulkan/icd.d/MoltenVK_icd.json"
PROGRAM, LIBRARY = "Contents/MacOS/opensupcom", "Contents/Frameworks/libMoltenVK.dylib"
work = pathlib.Path(tempfile.mkdtemp()).resolve()
failed = count = 0


def compile_c(to, text, *options, system="26.0", arch="arm64"):
    to.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(["xcrun", "clang", "-x", "c", "-", "-o", to, "-arch", arch,
                    f"-mmacosx-version-min={system}", *options], input=text, text=True, check=True)


def library(to, **more):
    compile_c(to, "int one(void) { return 1; }", "-dynamiclib",
              "-install_name", "@rpath/libMoltenVK.dylib", **more)


def program(app, *options, text="int one(void); int main(void) { return one(); }"):
    compile_c(app / PROGRAM, text, "-x", "none", app / LIBRARY, "-Wl,-rpath,@executable_path/../Frameworks", *options)


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def info(app, **values):
    said = {"LSMinimumSystemVersion": "26.0", "CFBundleShortVersionString": "1.2.3",
            "LSApplicationCategoryType": "public.app-category.strategy-games", "LSSupportsGameMode": True, **values}
    (app / "Contents/Info.plist").write_bytes(plistlib.dumps(said))


def check(name, change, *expected):
    """`change` spoils a copy of the good app. Each fault is known by a part of its line."""
    global failed, count
    count += 1
    app = work / "spoilt.app"
    shutil.rmtree(app, ignore_errors=True)
    shutil.copytree(good, app)
    change(app)
    got = check_app.check(app, "1.2.3")
    if len(got) != len(expected) or any(part not in line for part, line in zip(expected, got)):
        failed += 1
        print("FAILED %s: %s, not %s" % (name, got, list(expected)))


good = work / "good.app"
library(good / LIBRARY)
program(good)
info(good)
write(good / MANIFEST, '{"ICD": {"library_path": "../../../Frameworks/libMoltenVK.dylib"}}')

check("an app that runs anywhere", lambda app: None)
check("a library for the system that built it", lambda app: library(app / LIBRARY, system="27.3"),
      "libMoltenVK.dylib needs macOS 27.3")
check("a library for an older system", lambda app: library(app / LIBRARY, system="11.0"))
check("a library for Intel", lambda app: library(app / LIBRARY, arch="x86_64"), "is for x86_64")
check("no minimum system", lambda app: info(app, LSMinimumSystemVersion=""),
      "does not say for which macOS")
check("no game to macOS", lambda app: info(app, LSApplicationCategoryType="public.app-category.utilities"),
      "does not say that it is a game")
check("no Game Mode", lambda app: info(app, LSSupportsGameMode=False), "does not say that it is a game")
check("another version", lambda app: info(app, CFBundleShortVersionString="1.2.2"), "version 1.2.2, not 1.2.3")
check("a library left out", lambda app: (app / LIBRARY).unlink(),
      "needs @rpath/libMoltenVK.dylib", "names ../../../Frameworks/libMoltenVK.dylib")
check("a library from Homebrew",
      lambda app: subprocess.run(["install_name_tool", "-change", "@rpath/libMoltenVK.dylib",
                                  "/opt/homebrew/lib/libMoltenVK.dylib", app / PROGRAM],
                                 check=True, capture_output=True),
      "needs /opt/homebrew/lib/libMoltenVK.dylib")
check("a folder of the building computer", lambda app: program(app, "-Wl,-rpath,/opt/homebrew/lib"),
      "looks for libraries in /opt/homebrew/lib")
check("a path of the building computer",
      lambda app: program(app, text='int one(void); const char* made = "/Users/somebody/src/main.cpp";'
                                    "int main(void) { return one() + made[0]; }"),
      "/Users/somebody/src/main.cpp")
check("a manifest among the libraries", lambda app: write(app / "Contents/Frameworks/a.json", "{}"),
      "a.json is no program")
check("a program among the resources", lambda app: shutil.copy(app / LIBRARY, app / "Contents/Resources/a"),
      "Resources/a is a program outside")
check("a manifest that names another place",
      lambda app: write(app / MANIFEST, '{"ICD": {"library_path": "./libMoltenVK.dylib"}}'),
      "names ./libMoltenVK.dylib")
check("no manifest", lambda app: (app / MANIFEST).unlink(), "manifest of the graphics driver is missing")

shutil.rmtree(work)
print("%d of %d passed" % (count - failed, count))
sys.exit(1 if failed else 0)
