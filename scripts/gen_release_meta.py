#!/usr/bin/env python3
"""gen_release_meta.py - regenerate update.json and CHANGELOG-latest.md

KernelSU's module updater reads two things through module.prop's updateJson:

  1. update.json: version, versionCode, zipUrl, changelog
  2. the changelog URL that JSON points to

Maintaining both by hand drifts: versionCode can disagree with the packaged
module.prop, and the changelog URL can end up pointing at the whole history
instead of the current release.

This script derives both from the build output and the changelogs:

  versionCode  <- dist/version-code.txt (written by build.yml while packaging,
                  identical to module.prop inside the zip)
  version      <- --version (the release tag)
  zipUrl       <- built from the tag and the fixed asset name
  changelog    <- current version's section from docs/CHANGELOG.md followed by
                  docs/CHANGELOG.zh-CN.md, English first

Usage:
    python3 scripts/gen_release_meta.py --version v0.2.0 --dist dist

Run from the repository root. Rewrites update.json and docs/CHANGELOG-latest.md
in place.
"""

import argparse
import json
import re
import sys
from pathlib import Path

REPO = "misaka5202/zram-lkm"
BRANCH = "main"
PACKAGE_PREFIX = "zram-lkm"


def extract_entry(changelog: Path, version: str) -> str:
    """Return the `## <version>` section up to the next `## ` heading."""
    if not changelog.exists():
        return ""
    text = changelog.read_text(encoding="utf-8", errors="replace")
    lines = text.split("\n")

    bare = version[1:] if version.startswith("v") else version
    patterns = [rf"^##\s+{re.escape(v)}(\s|$|—|-)"
                for v in dict.fromkeys([version, bare, "v" + bare])]

    start = None
    for i, line in enumerate(lines):
        if any(re.match(p, line) for p in patterns):
            start = i
            break
    if start is None:
        return ""

    end = len(lines)
    for i in range(start + 1, len(lines)):
        if lines[i].startswith("## "):
            end = i
            break

    entry = "\n".join(lines[start:end]).rstrip()
    # Drop a trailing horizontal rule and any "full history" footer.
    entry = re.sub(r"\n---\s*\n.*$", "", entry, flags=re.S)
    return entry.rstrip()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--version", required=True,
                    help="release tag, e.g. v0.2.0")
    ap.add_argument("--dist", type=Path, default=Path("dist"),
                    help="build output directory containing version-code.txt")
    ap.add_argument("--repo-root", type=Path, default=Path("."))
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    root = args.repo_root.resolve()
    version = args.version

    vc_file = args.dist / "version-code.txt"
    if not vc_file.exists():
        sys.exit(f"  missing {vc_file}; build.yml must write it while packaging, "
                 f"otherwise update.json cannot match the packaged versionCode")

    raw = vc_file.read_text(encoding="utf-8", errors="replace").strip()
    if not re.fullmatch(r"\d{8,14}", raw):
        sys.exit(f"  {vc_file} is not a numeric timestamp: {raw!r}")
    version_code = int(raw)

    # KernelSU declares versionCode as a Kotlin Int; values above
    # Integer.MAX_VALUE fail to parse and update checks break.
    if version_code > 2**31 - 1:
        sys.exit(f"  versionCode {raw} = {version_code:,} exceeds int32 "
                 f"(Integer.MAX_VALUE = {2**31 - 1:,})")
    if version_code <= 0:
        sys.exit(f"  versionCode must be positive, got {version_code}")

    en = extract_entry(root / "docs" / "CHANGELOG.md", version)
    zh = extract_entry(root / "docs" / "CHANGELOG.zh-CN.md", version)

    if not en and not zh:
        sys.exit(f"  no {version} entry in docs/CHANGELOG.md or "
                 f"docs/CHANGELOG.zh-CN.md; add the changelog before releasing")

    parts = []
    if en:
        parts.append(en)
    if zh:
        parts.append("---\n\n" + zh)
    latest = "\n\n".join(parts) + "\n"

    manifest = {
        "version": version,
        "versionCode": version_code,
        "zipUrl": f"https://github.com/{REPO}/releases/download/{version}/"
                  f"{PACKAGE_PREFIX}-{version}-arm64.zip",
        "changelog": f"https://raw.githubusercontent.com/{REPO}/{BRANCH}/"
                     f"docs/CHANGELOG-latest.md",
    }

    latest_path = root / "docs" / "CHANGELOG-latest.md"
    manifest_path = root / "update.json"

    print(f"  version      = {version}")
    print(f"  versionCode  = {version_code}")
    print(f"  zipUrl       = {manifest['zipUrl']}")
    print(f"  changelog    = {manifest['changelog']}")
    print(f"  CHANGELOG-latest.md  {len(latest.encode())} bytes  "
          f"(English {'yes' if en else 'no'} / Chinese {'yes' if zh else 'no'})")

    if args.dry_run:
        print("  --dry-run, nothing written")
        return 0

    latest_path.write_text(latest, encoding="utf-8", newline="\n")
    manifest_path.write_text(
        json.dumps(manifest, indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8", newline="\n")
    print(f"  wrote {latest_path.name} and {manifest_path.name}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
