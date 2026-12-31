#!/bin/bash
# Builds OpenSupcom on a Mac, from nothing. Everything it fetches goes into .deps in this folder,
# and nothing is installed on the computer. Run it again after `git pull`.
#
#   ./build.sh            build, then ask whether to start
#   ./build.sh --start    build and start
#   ./build.sh --no-start build only
#   ./build.sh --jobs 4   compile that many files at a time
#
# Delete .deps and build-rel to begin again.
set -euo pipefail
cd "$(dirname "$0")"

HELP=https://github.com/opensupcom/opensupcom/blob/main/docs/building/macos.md#when-buildsh-stops
MOLTENVK=1.4.1
MOLTENVK_SHA256=5ea0c259df7ded9a275444820f09cced54d6e5a7c7a31d262de62a5cdb7e15cf
# The last pkgconf that runs with the Python 3.9 of Apple's tools.
CMAKE_PIP="cmake==3.31.6 --hash=sha256:da9d4fd9abd571fd016ddb27da0428b10277010b23bb21e3678f8b9e96e1686e"
PKGCONF_PIP="pkgconf==2.4.3.post2 --hash=sha256:7c90084ac070447370240f2df664786726ab2a399e51677d3dba10cf7cd0cc36 --hash=sha256:e9adb489a4a52dad6f6029d5dffd2d4e4262b5b9387ae34869ef5576ce7834e9"

say() { printf '\n==> %s\n' "$*"; }
stop() {
    printf '\nOpenSupcom build error: %s\n\nMore help: %s\n' "$*" "$HELP" >&2
    exit 1
}

start=ask jobs=
while [ $# -gt 0 ]; do
    case $1 in
        --start) start=yes ;;
        --no-start) start=no ;;
        --jobs) shift; jobs=${1:-} ;;
        -h | --help) sed -n '2,11s/^# \{0,1\}//p' "$0"; exit 0 ;;
        *) stop "unknown option '$1'. ./build.sh --help lists what there is." ;;
    esac
    shift
done
case $jobs in *[!0-9]*) stop "--jobs needs a number." ;; esac

[ "$(uname -s)" = Darwin ] || stop "this script is for macOS. docs/building has a page for Linux and one for Windows."
[ "$(uname -m)" = arm64 ] || echo "Note: this is an Intel Mac, and nobody has tried OpenSupcom on one yet."

# Apple's compiler. What Apple says is shown as it is: it is what one finds on the web.
apple() { apple_says=$(xcrun clang++ --version 2>&1); }
if ! apple; then
    echo "$apple_says"
    case $apple_says in
        *license*) stop "Xcode's license is not accepted yet. Accept it with

    sudo xcodebuild -license accept

and run ./build.sh again." ;;
    esac
    missing="the Xcode Command Line Tools are not installed.

They are Apple's compiler, free, about 1 GB. Install them with

    xcode-select --install

A window opens: click Install, wait until it has finished, and run ./build.sh again.
If no window opens, look in System Settings > General > Software Update."
    [ -t 0 ] || stop "$missing"
    printf "\nThe Xcode Command Line Tools are missing. They are Apple's compiler, free, about 1 GB.\n"
    read -r -p "Open Apple's installer now? [Y/n] " answer
    case $answer in [nN]*) stop "$missing" ;; esac
    xcode-select --install 2> /dev/null || true
    echo "A window has opened: click Install. This goes on by itself when it has finished (Ctrl+C stops it)."
    until apple; do sleep 10; done
fi

deps=$PWD/.deps
mkdir -p "$deps"

free=$(($(df -k . | awk 'NR == 2 { print $4 }') / 1048576))
[ "$free" -ge 5 ] || stop "there are only $free GB free on this disk. The build needs about 4."

# Shows what a step says, keeps it in .deps/build.log, and names the first error.
log=$deps/build.log
step() {
    "$@" 2>&1 | tee "$log" && return
    first=$(grep -m 3 -iE '(^|[^a-z])error[: ]' "$log" || tail -3 "$log")
    stop "this step did not work: $*

The first errors were:

$first

All of it is in $log. If the network was away, run ./build.sh again: it goes on where it stopped."
}
# One compiler wants up to 2 GB.
if [ -z "$jobs" ]; then
    jobs=$(sysctl -n hw.ncpu)
    fits=$(($(sysctl -n hw.memsize) / 2147483648))
    [ "$jobs" -le "$fits" ] || jobs=$fits
fi

# CMake 3.26 or later and pkg-config: what is there is used, the rest comes from PyPI.
new_enough() {
    command -v cmake > /dev/null || return 1
    cmake --version | awk 'NR == 1 { split($3, v, "."); exit !(v[1] > 3 || (v[1] == 3 && v[2] >= 26)) }'
}
[ ! -d "$deps/bin" ] || PATH=$deps/bin:$PATH
want=()
new_enough || want+=("$CMAKE_PIP")
command -v pkg-config > /dev/null || want+=("$PKGCONF_PIP")
if [ ${#want[@]} -gt 0 ]; then
    say "Fetching what is missing of CMake and pkg-config"
    rm -rf "$deps/tools" "$deps/bin"
    xcrun python3 -m venv "$deps/tools"
    printf '%s\n' "$CMAKE_PIP" "$PKGCONF_PIP" > "$deps/tools/wanted.txt"
    "$deps/tools/bin/pip" --disable-pip-version-check -q install --no-deps --require-hashes -r "$deps/tools/wanted.txt" ||
        stop "CMake and pkg-config could not be fetched from pypi.org. Is the network there?
With Homebrew you can install them yourself: brew install cmake pkg-config"
    mkdir "$deps/bin"
    ln -s "$deps"/tools/lib/python*/site-packages/cmake/data/bin/c* "$deps/bin/"
    ln -s "$deps"/tools/lib/python*/site-packages/pkgconf/.bin/pkgconf "$deps/bin/pkg-config"
    PATH=$deps/bin:$PATH
fi
export PATH

# The libraries are built by vcpkg, at the state that vcpkg.json names.
if [ -z "${VCPKG_ROOT:-}" ]; then
    baseline=$(sed -n 's/.*"builtin-baseline": *"\([0-9a-f]*\)".*/\1/p' vcpkg.json)
    VCPKG_ROOT=$deps/vcpkg
    if [ "$(git -C "$VCPKG_ROOT" rev-parse HEAD 2> /dev/null)" != "$baseline" ]; then
        say "Fetching vcpkg, which builds the libraries"
        # All commits, because some libraries are taken from older ones, but files only as needed.
        if [ ! -d "$VCPKG_ROOT/.git" ]; then
            rm -rf "$VCPKG_ROOT"
            git clone --filter=blob:none --no-checkout https://github.com/microsoft/vcpkg.git "$VCPKG_ROOT" ||
                stop "vcpkg could not be fetched from github.com. Is the network there?"
        elif ! git -C "$VCPKG_ROOT" cat-file -e "$baseline^{commit}" 2> /dev/null; then
            git -C "$VCPKG_ROOT" fetch origin
        fi
        git -C "$VCPKG_ROOT" checkout -q --detach "$baseline" ||
            stop "vcpkg could not be fetched from github.com. Is the network there?"
        rm -f "$VCPKG_ROOT/vcpkg"
    fi
    export VCPKG_DEFAULT_BINARY_CACHE=$deps/vcpkg-cache
    mkdir -p "$VCPKG_DEFAULT_BINARY_CACHE"
fi
[ -x "$VCPKG_ROOT/vcpkg" ] || "$VCPKG_ROOT/bootstrap-vcpkg.sh" -disableMetrics > /dev/null
export VCPKG_ROOT VCPKG_DISABLE_METRICS=1

# MoltenVK draws with Metal what is written for Vulkan.
if [ ! -f "${VK_ICD_FILENAMES:-}" ]; then
    export VK_ICD_FILENAMES=$deps/moltenvk-$MOLTENVK/MoltenVK/MoltenVK/dynamic/dylib/macOS/MoltenVK_icd.json
    if [ ! -f "$VK_ICD_FILENAMES" ]; then
        say "Fetching MoltenVK $MOLTENVK"
        half=$deps/moltenvk.half
        rm -rf "$half" && mkdir "$half"
        curl -fL --progress-bar -o "$half/MoltenVK.tar" \
            "https://github.com/KhronosGroup/MoltenVK/releases/download/v$MOLTENVK/MoltenVK-macos.tar" ||
            stop "MoltenVK could not be fetched from github.com. Is the network there?"
        echo "$MOLTENVK_SHA256  $half/MoltenVK.tar" | shasum -a 256 -c - > /dev/null ||
            stop "the MoltenVK that arrived is not the one that was asked for (its checksum differs). Try again."
        tar -xf "$half/MoltenVK.tar" -C "$half" && rm "$half/MoltenVK.tar"
        rm -rf "$deps/moltenvk-$MOLTENVK" && mv "$half" "$deps/moltenvk-$MOLTENVK"
    fi
fi

# CMakeLists.txt makes it for macOS 26 and later. On an older system, where nobody has tried it,
# it is made for that one, or macOS would refuse to open the app.
options=(-DVCPKG_INSTALL_OPTIONS=--clean-after-build)
macos=$(sw_vers -productVersion)
[ "${macos%%.*}" -ge 26 ] || options+=("-DCMAKE_OSX_DEPLOYMENT_TARGET=${macos%%.*}.0")

say "Preparing the build. The first time all libraries are built, which takes some minutes."
step cmake --preset macos "${options[@]}"
say "Building, $jobs files at a time"
step cmake --build --preset macos -j "$jobs"

say "Done: build-rel/OpenSupcom.app"
if [ $start = ask ] && [ -t 0 ]; then
    read -r -p "Start it now? [Y/n] " answer
    case $answer in [nN]*) start=no ;; *) start=yes ;; esac
fi
if [ $start = yes ]; then
    open build-rel/OpenSupcom.app
else
    echo "Start it with: open build-rel/OpenSupcom.app"
fi
