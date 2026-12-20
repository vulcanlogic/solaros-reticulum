#!/usr/bin/env python3
"""Vendor the RRCP and Dacar C++ ports verbatim at pinned revisions.

Every upstream tree is checked out at a pinned revision, copied verbatim, and
then the SolarOS overlay in patches/rrcp/overlay is copied on top. The
overlay's README.solaros.md must list every pin below, so the README and the
tree cannot drift apart. Unlike vendor_microreticulum.py this script applies
no source-level overlay patches: the C++ ports vendor cleanly and their
SolarOS integration happens in the build (see the vendored README).

The copies include the upstream CMake files and test suites. The SolarOS
module build (build.py) compiles explicit source lists and never invokes
them; they exist so the vendored set can be verified natively against the
upstream Unity suites (see the vendored README for the commands).
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
OVERLAY = ROOT / "patches" / "rrcp" / "overlay"

# name -> (repository, revision, [(source, destination)])
# A source ending in "/" copies the directory; destinations are relative to
# the output. Build directories are never part of a git checkout.
REPOSITORIES = {
    "rrcp": (
        "https://github.com/bergie/rrcp.git",
        "2eaa7ac1e6f1532cef866d26cef81b3f1eb0ed67",
        [
            ("cpp/", "rrcp/cpp/"),
            ("SPEC.md", "rrcp/SPEC.md"),
            ("README.md", "rrcp/README.md"),
        ],
    ),
    "dacar": (
        "https://github.com/bergie/dacar.git",
        "7afb8b88537bf9bb81e35c069d634500f1a773ef",
        [
            ("cpp/", "dacar/cpp/"),
            ("SPEC.md", "dacar/SPEC.md"),
            ("README.md", "dacar/README.md"),
        ],
    ),
}

EXCLUDED = [
    "rrcp/cpp/build",
    "dacar/cpp/build",
    "dacar/cpp/test",
]


def checkout(name: str, url: str, revision: str, source: Path | None, work: Path) -> Path:
    # An existing checkout is cloned from, not checked out in place.
    origin = url
    if source is not None and (source / name).is_dir():
        origin = str(source / name)
    path = work / name
    subprocess.run(["git", "clone", "--quiet", origin, str(path)], check=True)
    subprocess.run(["git", "-C", str(path), "checkout", "--quiet", revision], check=True)
    head = subprocess.run(
        ["git", "-C", str(path), "rev-parse", "HEAD"],
        check=True, capture_output=True, text=True,
    ).stdout.strip()
    if head != revision:
        raise ValueError(f"{name}: checked out {head}, expected {revision}")
    return path


def copy(checkout_path: Path, source: str, destination: str, output: Path) -> None:
    src = checkout_path / source
    dst = output / destination
    if source.endswith("/"):
        shutil.copytree(src, dst, dirs_exist_ok=True)
    else:
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--source",
        type=Path,
        help="directory holding existing checkouts named after each repository",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=ROOT / "vendor",
    )
    args = parser.parse_args()

    check_readme()

    with tempfile.TemporaryDirectory() as tmp:
        staging = Path(tmp) / "output"
        staging.mkdir()
        for name, (url, revision, files) in REPOSITORIES.items():
            path = checkout(name, url, revision, args.source, Path(tmp))
            for source, destination in files:
                copy(path, source, destination, staging)
        for relative in EXCLUDED:
            target = staging / relative
            if target.is_dir():
                shutil.rmtree(target)
            else:
                target.unlink(missing_ok=True)
        shutil.copytree(OVERLAY, staging, dirs_exist_ok=True)
        # The provenance README travels with the tree it documents (it also
        # lists Dacar's pin).
        shutil.copy2(OVERLAY / "README.solaros.md", staging / "rrcp" / "README.solaros.md")
        output = args.output
        for name in REPOSITORIES:
            if (output / name).exists():
                shutil.rmtree(output / name)
            shutil.copytree(staging / name, output / name)
    print(args.output)


def check_readme() -> None:
    readme = (OVERLAY / "README.solaros.md").read_text()
    for name, (_url, revision, _files) in REPOSITORIES.items():
        if f"`{revision}`" not in readme:
            raise ValueError(f"README.solaros.md does not list {name} at {revision}")


if __name__ == "__main__":
    main()
