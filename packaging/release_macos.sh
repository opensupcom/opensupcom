#!/bin/bash
# Makes the OpenSupcom.dmg that is offered as a release: docs/building/releasing.md.
# Two steps, because the key for signing need not be on the Mac that builds.
#
#   packaging/release_macos.sh build
#       builds the tag that is checked out and writes release/OpenSupcom-<version>-unsigned.zip
#   packaging/release_macos.sh sign <that zip> --identity <name> --notary-profile <name>
#       signs what is in it, has Apple check it, and writes release/OpenSupcom-<version>.dmg
#       --identity         the name or the hash of a "Developer ID Application" certificate
#       --notary-profile   what `xcrun notarytool store-credentials` has stored under this name
#
#   --trial    for either: takes what is checked out as it is, and signs with nobody's
#              signature. Needs no certificate and asks nothing of Apple. Not for others.
set -euo pipefail
cd "$(dirname "$0")/.."

PUBLIC=https://github.com/opensupcom/opensupcom.git

say() { printf '\n==> %s\n' "$*"; }
stop() { printf '\nrelease_macos.sh: %s\n' "$*" >&2; exit 1; }
usage() { sed -n '2,16s/^# \{0,1\}//p' "$0"; }

command=${1:-} zip='' identity='' profile='' trial=no
[ $# -eq 0 ] || shift
while [ $# -gt 0 ]; do
    case $1 in
        --identity) shift; identity=${1:-} ;;
        --notary-profile) shift; profile=${1:-} ;;
        --trial) trial=yes ;;
        -*) stop "unknown option '$1'" ;;
        *) [ -z "$zip" ] || stop "one zip at a time"; zip=$1 ;;
    esac
    shift
done

version=$(sed -n 's/^project(OpenSupcom VERSION \([0-9.]*\) .*/\1/p' CMakeLists.txt)
[ -n "$version" ] || stop "CMakeLists.txt does not say which version this is."
name=OpenSupcom-$version
[ $trial = no ] || name=$name-trial
out=$PWD/release
work=$out/work

# A release is what everybody can find under its tag: the licence asks for that, and nobody could
# look into a fault of it otherwise.
state_is_a_public_tag() {
    if [ $trial = yes ]; then
        echo "TRIAL: takes $(git describe --always --dirty) as it is. Do not give the result to anybody."
        return
    fi
    [ -z "$(git status --porcelain)" ] || stop "files were changed or added. Take a new clone, or commit them.
$(git status --short)"
    local tag=refs/tags/v$version here there
    here=$(git rev-parse -q --verify "$tag") || stop "there is no tag v$version, and CMakeLists.txt says version $version."
    [ "$(git rev-parse "$tag^{commit}")" = "$(git rev-parse HEAD)" ] ||
        stop "v$version is another commit than the one that is checked out: git checkout v$version"
    there=$(git ls-remote "$PUBLIC" "$tag" | cut -f 1)
    [ "$here" = "$there" ] || stop "$PUBLIC has ${there:-no} v$version, and here it is $here."
}

check() {
    local commit stamp
    packaging/audit_payload.py "$1" > "$out/payload.txt" || { cat "$out/payload.txt"; stop "$1 is not complete, or has too much in it."; }
    tail -1 "$out/payload.txt"
    packaging/check_app.py "$1" --version "$version" || stop "$1 would not run on every Mac."
    # As tools/verify_stamp.sh, but the Mac that signs need not have CMake.
    commit=$(git rev-parse HEAD)
    stamp=$(LC_ALL=C command grep -aoE 'build [0-9a-f]{40}(-dirty)?' "$1/Contents/MacOS/opensupcom" | sort -u)
    [ $trial = no ] || stamp=${stamp%-dirty}
    [ "$stamp" = "build $commit" ] || stop "$1 is '$stamp', and $commit is checked out."
    echo "built from $commit"
}

build() {
    state_is_a_public_tag
    # What an earlier build was told would count for this one as well.
    [ $trial = yes ] || [ ! -e build-rel ] || stop "build-rel is there already. Delete it, or take a new clone."
    local tools=${DEVELOPER_DIR:-$(xcode-select -p)}
    case $trial$tools in no*[Bb]eta*) stop "$tools is a beta of Apple's tools. Set DEVELOPER_DIR to the finished ones." ;; esac
    echo "Apple's tools: $tools"

    # Nothing of this shell's settings gets in: another vcpkg, another MoltenVK, a compiler flag.
    say "Building $name"
    env -i HOME="$HOME" PATH="$PATH" TMPDIR="${TMPDIR:-/tmp}" LANG=en_US.UTF-8 \
        ${DEVELOPER_DIR:+DEVELOPER_DIR="$DEVELOPER_DIR"} ./build.sh --no-start

    say "Taking out what only this computer needs"
    rm -rf "$work" && mkdir -p "$work"
    local app=$work/OpenSupcom.app library path
    ditto build-rel/OpenSupcom.app "$app"
    # The places of the object files, for a debugger. The names of the functions stay, for the
    # reports of a crash.
    strip -S "$app/Contents/MacOS/opensupcom"
    otool -l "$app/Contents/MacOS/opensupcom" | sed -n 's/^ *path \(\/.*\) (offset [0-9]*)$/\1/p' |
        while read -r path; do install_name_tool -delete_rpath "$path" "$app/Contents/MacOS/opensupcom"; done
    for library in "$app"/Contents/Frameworks/*.dylib; do
        # MoltenVK comes for Intel as well.
        [ "$(lipo -archs "$library")" = arm64 ] || lipo "$library" -thin arm64 -output "$library"
        strip -S "$library"
    done
    check "$app"

    ditto -c -k --norsrc --noextattr --keepParent "$app" "$out/$name-unsigned.zip"
    rm -rf "$work"
    say "Done. Its checksum, to compare on the Mac that signs:"
    (cd "$out" && shasum -a 256 "$name-unsigned.zip")
}

# Whether the certificate is the right one is seen afterwards, on what was signed.
is_signed() {
    local says
    codesign --verify --strict --verbose=1 "$1" || stop "$1 is not signed well."
    says=$(codesign --display --verbose=4 "$1" 2>&1)
    [ $trial = no ] || return 0
    case $says in *"Authority=Developer ID Application"*) ;; *) stop "$1 is not signed with a Developer ID Application certificate." ;; esac
    case $says in *"Timestamp="*) ;; *) stop "the signature of $1 has no time stamp." ;; esac
}

# notarise <what Apple gets> <what its ticket is attached to>
notarise() {
    local answer=$work/notary.plist id status
    # Its exit code does not say whether Apple has accepted it.
    xcrun notarytool submit "$1" --keychain-profile "$profile" --wait --output-format plist > "$answer" ||
        { cat "$answer"; stop "notarytool did not work."; }
    id=$(plutil -extract id raw "$answer")
    status=$(plutil -extract status raw "$answer")
    echo "Apple's answer to $id: $status"
    [ "$status" = Accepted ] || {
        xcrun notarytool log "$id" --keychain-profile "$profile"
        stop "Apple did not accept it."
    }
    xcrun stapler staple "$2"
    xcrun stapler validate "$2"
}

sign() {
    [ -f "$zip" ] || stop "sign needs the zip that 'build' has written."
    if [ $trial = yes ]; then
        identity=-
    elif [ -z "$identity" ] || [ -z "$profile" ]; then
        stop "sign needs --identity and --notary-profile, or --trial."
    else
        case $(basename "$zip") in *trial*) stop "$zip was built for a trial." ;; esac
    fi
    state_is_a_public_tag

    rm -rf "$work" && mkdir -p "$work/app" "$work/dmg"
    ditto -x -k "$zip" "$work/app"
    local app=$work/app/OpenSupcom.app dmg=$work/$name.dmg library options
    [ -d "$app" ] || stop "there is no OpenSupcom.app in $zip."
    say "Checking what was built"
    check "$app"

    say "Signing"
    options=(--force --sign "$identity" --timestamp)
    [ $trial = no ] || options=(--force --sign "$identity" --timestamp=none)
    # From the inside out: the signature of the app covers those of the libraries.
    for library in "$app"/Contents/Frameworks/*.dylib; do
        codesign "${options[@]}" --options runtime "$library"
        is_signed "$library"
    done
    if [ $trial = yes ]; then
        # The hardened runtime loads libraries of the same signer only, and nobody is not the
        # same as nobody. A real signature needs no exception.
        plutil -create xml1 "$work/trial.entitlements"
        plutil -insert 'com\.apple\.security\.cs\.disable-library-validation' -bool YES "$work/trial.entitlements"
        codesign "${options[@]}" --options runtime --entitlements "$work/trial.entitlements" "$app"
    else
        codesign "${options[@]}" --options runtime "$app"
    fi
    is_signed "$app"
    codesign --verify --deep --strict "$app"

    say "Starting the signed app, without a window"
    local code=0
    tools/test_installed_bundle.sh "$work/app" > "$out/start.txt" 2>&1 || code=$?
    [ $code -eq 0 ] || { cat "$out/start.txt"; stop "the signed app does not start here (code $code)."; }
    tail -1 "$out/start.txt"

    if [ $trial = no ]; then
        # The app as well as the .dmg, for whoever passes on the app alone to a Mac without network.
        say "Having the app checked by Apple, which takes some minutes"
        ditto -c -k --keepParent "$app" "$work/app.zip"
        notarise "$work/app.zip" "$app"
        syspolicy_check distribution "$app"
    fi

    say "Packing"
    ditto "$app" "$work/dmg/OpenSupcom.app"
    ln -s /Applications "$work/dmg/Applications"
    # Of macOS 26 and later. hdiutil, which every older guide names, is deprecated.
    diskutil image create from --format ULMO --volumeName "OpenSupcom $version" "$work/dmg" "$dmg" > /dev/null
    codesign "${options[@]}" "$dmg"
    is_signed "$dmg"

    if [ $trial = no ]; then
        say "Having the .dmg checked by Apple"
        notarise "$dmg" "$dmg"
        spctl --assess --type open --context context:primary-signature --verbose=2 "$dmg"
    fi

    say "Checking what is in $name.dmg"
    local volume=$work/volume
    mkdir "$volume"
    diskutil image attach --readOnly --nobrowse --mountPoint "$volume" "$dmg" > /dev/null
    trap 'diskutil eject "'"$volume"'" || true' EXIT
    check "$volume/OpenSupcom.app"
    codesign --verify --deep --strict "$volume/OpenSupcom.app"
    [ $trial = yes ] || spctl --assess --type execute --verbose=2 "$volume/OpenSupcom.app"
    # For a moment another program may be looking into the new volume.
    local try
    for try in 1 2 3 4 5; do
        diskutil eject "$volume" > /dev/null 2>&1 && break
        [ "$try" -lt 5 ] || stop "$volume cannot be ejected."
        sleep 3
    done
    trap - EXIT

    # Only now, so that nobody takes one that Apple refused for a release. The checksum last,
    # because Apple's ticket changes the file.
    mv -f "$dmg" "$out/"
    rm -rf "$work"
    say "Done: $out/$name.dmg"
    (cd "$out" && shasum -a 256 "$name.dmg" | tee "$name.dmg.sha256")
    # Under a name without the version, so that one address always leads to the newest release.
    cp -X "$out/$name.dmg" "$out/OpenSupcom.dmg"
}

case $command in
    build) [ -z "$zip" ] || stop "build takes no file"; mkdir -p "$out"; build ;;
    sign) mkdir -p "$out"; sign ;;
    -h | --help) usage ;;
    *) usage >&2; exit 2 ;;
esac
