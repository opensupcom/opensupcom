# Making a release for macOS

For maintainers. A release is a `.dmg` with `OpenSupcom.app` in it, signed with a *Developer ID* and notarised by Apple, so that
it opens on any Mac with Apple Silicon and macOS 26 or later. `packaging/release_macos.sh` makes it, from a tag that everybody
can see. It has two steps, because the key need not be on the Mac that builds.

## Once, on the Mac that signs

1. A certificate **Developer ID Application** in the login keychain. It needs a membership in the Apple Developer Program;
   *Xcode > Settings > Accounts > Manage Certificates* makes one. `security find-identity -v -p codesigning` shows its name.
2. The access to Apple's notary service, stored in the keychain under a name of your choice:

   ```bash
   xcrun notarytool store-credentials opensupcom --apple-id <your Apple ID> --team-id <your team>
   ```

   It asks for an [app-specific password](https://support.apple.com/102654), not for that of your account.

Neither is ever written into a file of this repository.

## Each time

1. **The version:** `project(OpenSupcom VERSION ...)` in `CMakeLists.txt`. It stands nowhere else. In
   [CHANGELOG.md](../../CHANGELOG.md) the date takes the place of "not released yet". Merge that into `main`.
2. **Nothing changes outside our own folders:** `ctest --test-dir build-rel -R own_folders_gate --output-on-failure` with both
   games (`tools/check_own_folders.py`). Neither of the two may be skipped.
3. **The tag** is `v` and the version, on that commit: `git tag -a v0.1.1 -m "OpenSupcom 0.1.1"`, and push it.
4. **Build,** in a new clone on any Mac with Apple Silicon:

   ```bash
   git clone --branch v0.1.1 https://github.com/opensupcom/opensupcom release-0.1.1
   cd release-0.1.1
   packaging/release_macos.sh build
   ```

   This runs the same `build.sh` as everybody, without the settings of your shell. The result is
   `release/OpenSupcom-0.1.1-unsigned.zip`, and its checksum is printed. Keep the folder: `build-rel` there has the debug
   symbols that belong to this release. Where a beta of Xcode is the default, put
   `DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer` before the command.
5. **Sign,** in a clone of the same tag on the Mac that has the key. Compare the checksum of the zip first.

   ```bash
   packaging/release_macos.sh sign <the zip> --notary-profile opensupcom \
     --identity "Developer ID Application: <name> (<team>)"
   ```

   It starts the signed app once without a window, sends first the app and then the `.dmg` to Apple, waits for the answers, and
   writes `OpenSupcom-0.1.1.dmg`, `OpenSupcom-0.1.1.dmg.sha256` and `OpenSupcom.dmg` into `release`. The last is the same file
   as the first.
6. **Try it** as a stranger would, on a Mac that has never built it: download it with a browser, drag the app to *Applications*,
   open it from there, and choose a game folder in *Documents*, *Downloads* or on an external disk.
7. **Offer it:** a release on GitHub at the tag, with the three files. Its text begins with the part of CHANGELOG.md for this
   version. The website and the README lead to
   `releases/latest/download/OpenSupcom.dmg`, which works only if that name is there and the release is no *pre-release*.

## What the script refuses

- files that were changed or added, a commit without the tag of its version, a tag that GitHub does not have, and in `build` a
  `build-rel` from before and a beta of Apple's tools;
- an app with a file too many or too few (`packaging/audit_payload.py`);
- an app that would run only on the Mac that built it (`packaging/check_app.py`): a library that is neither in the app nor in
  macOS, a library for a newer macOS or another processor, or a path of the building computer;
- a program that was built from another commit than the one that is checked out;
- a certificate of another kind, and an answer from Apple other than `Accepted`. Then it prints Apple's reasons.

The app is signed with the *hardened runtime* and without any exception from it (entitlement). OpenSupcom makes no code while it
runs, and the libraries in the app have the same signature as the program, which is what the hardened runtime asks for.

## To try the script

`--trial` takes what is checked out as it is, signs with nobody's signature and asks nothing of Apple:

```bash
packaging/release_macos.sh build --trial
packaging/release_macos.sh sign release/*-trial-unsigned.zip --trial
```

The result is for this Mac alone. It has one exception from the hardened runtime, because two files that are signed by nobody
do not count as signed by the same.
