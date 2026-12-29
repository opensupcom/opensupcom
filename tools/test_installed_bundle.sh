#!/usr/bin/env bash
# The finished OpenSupcom.app starts anywhere, without the source, without a network and without
# settings, as it does from the Finder.
#   1. takes the app of a finished build and copies it to a temporary folder
#   2. puts the build's own copy of the setup screen's files aside, so that the app cannot use it
#   3. starts it from another folder, with a home of its own and without OSC_* variables (--first-run-frames)
#   4. checks that it has drawn, and that its files came from inside the copied app
# Exit codes: 0 fine, 1 a fault, 77 if there can be no window here.
# Usage: tools/test_installed_bundle.sh [path-to-build-dir]    (build-rel)
set -u

REPO="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${1:-${REPO}/build-rel}"

# Nothing is taken from this computer's settings, not even the Vulkan driver, because the app
# brings its own.

APP_SRC="${BUILD}/OpenSupcom.app"
if [ ! -d "${APP_SRC}" ]; then
    echo "installed-bundle: no .app at ${APP_SRC}" >&2
    echo "  build first: cmake --preset macos && cmake --build --preset macos" >&2
    exit 2
fi

EXEC_SRC="${APP_SRC}/Contents/MacOS/opensupcom"
if [ ! -x "${EXEC_SRC}" ]; then
    echo "installed-bundle: ${EXEC_SRC} is missing or not executable" >&2
    exit 2
fi

# A new home and a new folder. On macOS the home does not come from $HOME, so --config is given
# as well, or it would read the user's real settings.
WORK="$(mktemp -d -t osc-installed-bundle)"
cleanup() { rm -rf "${WORK}"; }
trap cleanup EXIT

mkdir -p "${WORK}/home" "${WORK}/cwd" "${WORK}/out"
APP_DST="${WORK}/OpenSupcom.app"

# The app has its own Vulkan driver.
for _need in \
    "Contents/Resources/vulkan/icd.d/MoltenVK_icd.json" \
    "Contents/Frameworks/libMoltenVK.dylib"
do
    if [ ! -f "${APP_SRC}/${_need}" ]; then
        echo "installed-bundle: ${APP_SRC}/${_need} is missing -- the app has" >&2
        echo "  no graphics driver and will not start outside a developer" >&2
        echo "  shell. See cmake/osc_bundle.cmake section 1b." >&2
        exit 1
    fi
done

# Copied, because that is how people move it.
cp -R "${APP_SRC}" "${APP_DST}"

# The build puts copies beside the program for those who develop it. They are taken out here, so
# that the app cannot use them.
rm -rf "${APP_DST}/Contents/MacOS/assets" \
       "${APP_DST}/Contents/MacOS/bootstrap"

# The program also knows the folder of vcpkg's libraries on this computer, and would take a Vulkan
# loader from there that the app has not got. No other computer has that folder. A released app
# does not name it, and stays as it was signed.
EXEC_DST="${APP_DST}/Contents/MacOS/opensupcom"
otool -l "${EXEC_DST}" | sed -n 's/^ *path \(\/.*\) (offset [0-9]*)$/\1/p' |
    while read -r folder; do
        install_name_tool -delete_rpath "${folder}" "${EXEC_DST}" || exit 1
    done || exit 1

# The build's own files go aside for the time of the test, and are put back also by the next run
# if this one was killed.
for folder in "${BUILD}/resources/bootstrap" "${BUILD}/bootstrap"; do
    if [ -d "${folder}.disabled-by-gate" ] && [ ! -d "${folder}" ]; then
        echo "putting back ${folder}, which a killed run of this gate had moved"
        mv "${folder}.disabled-by-gate" "${folder}"
    fi
done
if [ -d "${BUILD}/resources/bootstrap" ]; then
    mv "${BUILD}/resources/bootstrap" "${BUILD}/resources/bootstrap.disabled-by-gate"
    RESTORE_BOOTSTRAP=1
else
    RESTORE_BOOTSTRAP=0
fi
# And those beside the program.
if [ -d "${BUILD}/bootstrap" ]; then
    mv "${BUILD}/bootstrap" "${BUILD}/bootstrap.disabled-by-gate"
    RESTORE_BIN_BOOTSTRAP=1
else
    RESTORE_BIN_BOOTSTRAP=0
fi
restore() {
    [ "${RESTORE_BOOTSTRAP}" = 1 ] && \
        mv "${BUILD}/resources/bootstrap.disabled-by-gate" \
           "${BUILD}/resources/bootstrap" 2>/dev/null || true
    [ "${RESTORE_BIN_BOOTSTRAP}" = 1 ] && \
        mv "${BUILD}/bootstrap.disabled-by-gate" "${BUILD}/bootstrap" 2>/dev/null || true
}
trap 'restore; cleanup' EXIT

# Without any OSC_* variable and without a window that can be seen. Twelve pictures are enough.
set +e
# The program within the copy, or it would find the files of the first one.
OUTPUT="$(
    cd "${WORK}/cwd" && \
    env -i \
        PATH="${PATH}" \
        HOME="${WORK}/home" \
        TMPDIR="${WORK}" \
        USER="${USER:-osc}" \
        SHELL="${SHELL:-/bin/sh}" \
        LANG="${LANG:-en_US.UTF-8}" \
        --unset=OSC_FA_PATH \
        --unset=OSC_FAF_PATH \
        --unset=OSC_INIT \
        --unset=OSC_PROFILE \
        --unset=OSC_VANILLA_INIT \
        --unset=OSC_FAF_INIT \
        "${EXEC_DST}" \
            --config "${WORK}/home/config.json" \
            --hidden-window \
            --first-run-frames 12 \
            --capture-dir ../out 2>&1
)"
RC=$?
set -e

restore
printf '%s\n' "${OUTPUT}"

# Without a desktop or a graphics card it cannot be said, so it skips. Vulkan itself has to work,
# because the app brings the loader and the driver.
if printf '%s' "${OUTPUT}" | grep -qE 'Failed to initialize GLFW|Failed to create GLFW window|No suitable Vulkan GPU found'; then
    echo "installed-bundle: no usable window on this host -- skipping"
    exit 77
fi

# A start without settings is no error, so there must be none in the log.
if printf '%s' "${OUTPUT}" | grep -qE '\[error\]'; then
    echo "installed-bundle: an [error] line appeared during first run" >&2
    exit 1
fi

if ! printf '%s' "${OUTPUT}" | grep -q 'FRAME-GATE presented=1'; then
    echo "installed-bundle: never presented a first-run frame" >&2
    exit 1
fi

# The folder that it names has to be in the copy.
if ! printf '%s' "${OUTPUT}" | grep -F "bundled setup resources loaded from ${APP_DST}/Contents/Resources/bootstrap" >/dev/null; then
    echo "installed-bundle: the engine did not load its resources from inside the bundle" >&2
    echo "  expected: ...loaded from ${APP_DST}/Contents/Resources/bootstrap" >&2
    echo "  the build tree's staged copy was renamed out of the way; if this" >&2
    echo "  passes on the developer's machine but fails here, the bundle is" >&2
    echo "  not what the product reads. See platform_paths_mac.mm." >&2
    exit 1
fi

if [ ! -f "${WORK}/out/first_run.png" ]; then
    echo "installed-bundle: no capture written to ${WORK}/out/first_run.png" >&2
    exit 1
fi

if [ "${RC}" -ne 0 ]; then
    echo "installed-bundle: engine exited ${RC}" >&2
    exit 1
fi

# All that belongs to it is there.
for f in \
    "Contents/MacOS/opensupcom" \
    "Contents/Info.plist" \
    "Contents/Resources/AppIcon.icns" \
    "Contents/Resources/LICENSE" \
    "Contents/Resources/PROVENANCE.txt" \
    "Contents/Resources/bootstrap/bootstrap.manifest"; do
    if [ ! -f "${APP_DST}/${f}" ]; then
        echo "installed-bundle: ${APP_DST}/${f} is missing from the bundle" >&2
        exit 1
    fi
done

# What is in the app, and its licences. Of the copy, because that is what people get.
AUDIT="$(cd "$(dirname "$0")/.." && pwd)/packaging/audit_payload.py"
if [ ! -f "${AUDIT}" ]; then
    echo "installed-bundle: audit script missing at ${AUDIT}" >&2
    exit 2
fi
# It says what it has found.
if ! python3 "${AUDIT}" "${APP_DST}"; then
    echo "installed-bundle: payload audit FAILED -- see above" >&2
    exit 1
fi

echo "installed-bundle: PASS -- app reached first-run frame from bundle"
