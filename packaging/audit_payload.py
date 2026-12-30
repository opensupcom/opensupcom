#!/usr/bin/env python3
"""What is in OpenSupcom.app: only files that we know, and all of them. Nothing of the game or
of FAF may get in, no picture, sound, font or script.
Known are the files that bootstrap.manifest names, because the setup screen opens no others,
the ones in the list below, and every licence that NOTICE or THIRD_PARTY_NOTICES.md names.
All of these have to be there, and nothing else may be in LICENSES/.
    python3 packaging/audit_payload.py [path/to/OpenSupcom.app]    (build-rel/OpenSupcom.app)
Exit codes: 0 fine, 1 a file is missing or unknown, 2 no app.
"""
from __future__ import annotations

import os
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

# -- The files that the manifest does not name --
# Where they come from is written in cmake/PROVENANCE.txt and
# src/bootstrap/assets/PROVENANCE.txt. Paths within the app.
PACKAGING_ALLOWLIST = {
    "Contents/MacOS/opensupcom",
    "Contents/Info.plist",
    "Contents/Resources/AppIcon.icns",
    "Contents/Resources/LICENSE",
    "Contents/Resources/NOTICE",
    "Contents/Resources/THIRD_PARTY_NOTICES.md",
    "Contents/Resources/PROVENANCE.txt",      # packaging provenance (cmake/)
    # The manifest does not name itself.
    "Contents/Resources/bootstrap/bootstrap.manifest",
    # Where the files of the setup screen come from.
    "Contents/Resources/bootstrap/assets/PROVENANCE.txt",
    # The same for its pictures.
    "Contents/Resources/bootstrap/assets/PROVENANCE-visual-package.txt",
    # The Vulkan loader and MoltenVK, without which the app does not start, and their licences.
    # The loader has its version in its name, so classify() goes by the beginning. Only
    # libraries may be in Frameworks, or the app cannot be signed.
    "Contents/Frameworks/libMoltenVK.dylib",
    "Contents/Resources/vulkan/icd.d/MoltenVK_icd.json",
    "Contents/Resources/LICENSE-MoltenVK.txt",
    "Contents/Resources/LICENSE-Vulkan-Loader.txt",
    # The licence of the font, which has to go with it. The program does not load it, so it is
    # not in the manifest.
    "Contents/Resources/bootstrap/assets/OFL-ChakraPetch.txt",
}

# The logo is not here, because the manifest names it.

# Only an app that was signed has them: the checksums of all other files, and Apple's ticket.
SIGNATURE = "Contents/_CodeSignature/CodeResources"
TICKET = "Contents/CodeResources"

# Formats that only the game has: maps, blueprints, textures, sounds, compiled Lua. Never
# allowed, not even if the manifest names one.
RETAIL_SUFFIXES = (
    ".scmap", ".bp", ".dds", ".xwb", ".xsb",
    ".lua.luab", ".luac",
)

# Sounds and fonts are allowed if the manifest names them, because we have some of our own.
THIRD_PARTY_UNLESS_LISTED = (
    ".ogg", ".mp3", ".wav", ".flac",
    ".ttf", ".otf", ".dfont",
)

FORBIDDEN_SUFFIXES = RETAIL_SUFFIXES + THIRD_PARTY_UNLESS_LISTED

# The game's own folders. Ours is /bootstrap/lua/, so only the beginning of a path counts.
FORBIDDEN_PATH_PREFIXES = (
    "Contents/Resources/lua/",           # retail /lua/ root
    "Contents/Resources/units/",
    "Contents/Resources/projectiles/",
    "Contents/Resources/env/",
    "Contents/Resources/maps/",
    "Contents/Resources/textures/",
    "Contents/Resources/sounds/",
    "Contents/Resources/effects/",
    "Contents/Resources/fonts/",
    "Contents/Resources/movies/",
    "Contents/Resources/schook/",
)


@dataclass
class AuditResult:
    app: Path
    listed_by_manifest: list[str] = field(default_factory=list)
    packaging_allowlisted: list[str] = field(default_factory=list)
    unexpected: list[str] = field(default_factory=list)
    forbidden: list[tuple[str, str]] = field(default_factory=list)
    missing_from_bundle: list[str] = field(default_factory=list)

    @property
    def ok(self) -> bool:
        return not (self.unexpected or self.forbidden or self.missing_from_bundle)

    def file_count(self) -> int:
        # Every file there is. The missing ones are not among them.
        return (len(self.listed_by_manifest)
                + len(self.packaging_allowlisted)
                + len(self.unexpected)
                + len(self.forbidden))


def parse_manifest(manifest_path: Path) -> set[str]:
    """The files that the manifest names, read as bootstrap_resources.cpp does it: `#` begins a
    comment, one entry in a line, and paths from the manifest's own folder on.
    """
    listed: set[str] = set()
    if not manifest_path.is_file():
        return listed
    base = manifest_path.parent
    # The entries that end in a path. Others do not (`version 1`, `colour role RRGGBBAA`).
    path_directives = {"lua", "font", "image", "music", "init"}
    for raw in manifest_path.read_text(encoding="utf-8").splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        parts = line.split()
        if parts[0] not in path_directives:
            continue
        if len(parts) < 2:
            continue
        # The path is the last word.
        rel = parts[-1]
        # From the folder of the setup screen on.
        resolved = (base / rel).resolve()
        try:
            rel_to_base = resolved.relative_to(base)
        except ValueError:
            continue
        listed.add(rel_to_base.as_posix())
    return listed


def expected_manifest_paths(bundle_root: Path) -> set[str]:
    """As paths within the app."""
    manifest = bundle_root / "Contents/Resources/bootstrap/bootstrap.manifest"
    listed = parse_manifest(manifest)
    return {f"Contents/Resources/bootstrap/{p}" for p in listed}


RESOURCES = "Contents/Resources/"


def licences_in(notice: str) -> set[str]:
    return set(re.findall(r"LICENSES/[\w./-]+\.txt", notice))


def named_licences(bundle_root: Path) -> set[str]:
    """The files under LICENSES/ that the two notices in the bundle name."""
    named: set[str] = set()
    for notice in ("NOTICE", "THIRD_PARTY_NOTICES.md"):
        path = bundle_root / RESOURCES / notice
        if path.is_file():
            named |= licences_in(path.read_text(encoding="utf-8"))
    return {RESOURCES + name for name in named}


def classify(bundle_root: Path) -> AuditResult:
    result = AuditResult(app=bundle_root)
    licences = named_licences(bundle_root)
    if not licences:
        result.missing_from_bundle.append(
            RESOURCES + "THIRD_PARTY_NOTICES.md with the licences it names")
    manifest_expected = expected_manifest_paths(bundle_root)
    if not manifest_expected:
        result.missing_from_bundle.append(
            "Contents/Resources/bootstrap/bootstrap.manifest")

    # In order.
    seen_files: set[str] = set()
    for dirpath, _dirs, files in os.walk(bundle_root):
        for f in sorted(files):
            full = Path(dirpath) / f
            try:
                rel = full.relative_to(bundle_root)
            except ValueError:
                continue
            rel_str = rel.as_posix()
            seen_files.add(rel_str)

    # If one of these is missing the app would not start.
    for path in sorted(manifest_expected | PACKAGING_ALLOWLIST | licences):
        if path not in seen_files:
            result.missing_from_bundle.append(path)
        elif path in licences and not (bundle_root / path).stat().st_size:
            result.missing_from_bundle.append(path + " (empty)")

    for rel_str in sorted(seen_files):
        suffix = os.path.splitext(rel_str)[1].lower()

        # First of all, so that no list can allow it.
        if suffix in RETAIL_SUFFIXES:
            result.forbidden.append(
                (rel_str, f"retail format {suffix}, forbidden even if listed"))
            continue

        # The loader, with any version, but only in this folder.
        if (rel_str.startswith("Contents/Frameworks/libvulkan.")
                and rel_str.endswith(".dylib")):
            result.packaging_allowlisted.append(rel_str)
            continue

        if rel_str in licences or rel_str in (SIGNATURE, TICKET):
            result.packaging_allowlisted.append(rel_str)
            continue

        # The files of the list.
        if rel_str in PACKAGING_ALLOWLIST:
            result.packaging_allowlisted.append(rel_str)
            continue
        if rel_str in manifest_expected:
            result.listed_by_manifest.append(rel_str)
            continue

        # Unknown. Some are forbidden, and the others are only not in the list.
        if suffix in FORBIDDEN_SUFFIXES:
            result.forbidden.append((rel_str, f"forbidden suffix {suffix}"))
            continue
        if any(rel_str.startswith(p) for p in FORBIDDEN_PATH_PREFIXES):
            result.forbidden.append((rel_str, "retail/FAF path prefix"))
            continue
        result.unexpected.append(rel_str)

    return result


def main(argv: list[str]) -> int:
    if len(argv) > 1:
        app_path = Path(argv[1])
    else:
        app_path = Path(__file__).resolve().parent.parent / "build-rel" / "OpenSupcom.app"

    if not app_path.is_dir():
        print(f"audit-payload: no .app at {app_path}", file=sys.stderr)
        return 2

    print(f"audit-payload: walking {app_path}")
    result = classify(app_path.resolve())

    # First those of the manifest.
    print(f"  manifest-listed files: {len(result.listed_by_manifest)}")
    for p in result.listed_by_manifest:
        print(f"    [manifest] {p}")
    print(f"  packaging-allowlisted: {len(result.packaging_allowlisted)}")
    for p in result.packaging_allowlisted:
        print(f"    [pkg]      {p}")

    if result.missing_from_bundle:
        print(f"  MISSING from bundle ({len(result.missing_from_bundle)}):",
              file=sys.stderr)
        for p in result.missing_from_bundle:
            print(f"    {p}", file=sys.stderr)

    if result.unexpected:
        print(f"  UNEXPECTED files ({len(result.unexpected)}):",
              file=sys.stderr)
        for p in result.unexpected:
            print(f"    {p}", file=sys.stderr)

    if result.forbidden:
        print(f"  FORBIDDEN payloads ({len(result.forbidden)}):",
              file=sys.stderr)
        for p, why in result.forbidden:
            print(f"    {p}  ({why})", file=sys.stderr)

    print(f"audit-payload: total files {result.file_count()}, "
          f"first-party-only {'PASS' if result.ok else 'FAIL'}")
    return 0 if result.ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
