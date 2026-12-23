#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Pinned Icarus source and complete redistribution materials."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
import shutil
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
VERSION = "13.0"
TAG = "v13_0"
COMMIT = "dfeee909ed9f20b4870dd93423156c0170c0e1ff"
URL = f"https://codeload.github.com/steveicarus/iverilog/tar.gz/{COMMIT}"
SHA256 = "c3a18398dd25073845550af2f35926193f4d3aa7cd7080122bdc501f59717c00"


def fetch_source(work: Path) -> Path:
    """Return a pristine extraction of the verified, pinned source archive.

    Build recipes must copy this directory before generating or changing files.
    """
    work = Path(work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    archive = work / f"iverilog-{COMMIT}.tar.gz"
    if not archive.exists():
        partial = archive.with_suffix(".partial")
        try:
            with urllib.request.urlopen(URL, timeout=120) as response, partial.open("wb") as output:
                shutil.copyfileobj(response, output)
            partial.replace(archive)
        finally:
            partial.unlink(missing_ok=True)
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    if digest != SHA256:
        raise RuntimeError(f"Icarus source checksum mismatch: {archive}")
    source = work / f"iverilog-{COMMIT}"
    if not source.exists():
        with tarfile.open(archive) as package:
            for entry in package.getmembers():
                target = (work / entry.name).resolve()
                if not target.is_relative_to(source) or entry.issym() or entry.islnk():
                    raise RuntimeError(f"Unexpected source archive member: {entry.name}")
            package.extractall(work)
    if not (source / "configure.ac").is_file():
        raise RuntimeError(f"Incomplete Icarus sources: {source}")
    return source


def bundle_sources(source: Path, destination: Path, recipe_paths=(), patch_paths=()) -> Path:
    """Package complete upstream sources, build recipes and modifications.

    The destination also receives the upstream license and a machine-readable
    manifest. The resulting archive belongs with every binary distribution.
    """
    source, destination = Path(source).resolve(), Path(destination).resolve()
    destination.mkdir(parents=True, exist_ok=True)
    archive = destination / f"iverilog-{TAG}-sources.tar.gz"
    recipes = list(dict.fromkeys([Path(__file__), ROOT / "packaging/icarus/README.md",
                                  *(Path(p) for p in recipe_paths)]))
    patches = [Path(p) for p in patch_paths]
    top = f"iverilog-{TAG}-sources"
    materials = {}
    with tarfile.open(archive, "w:gz") as output:
        output.add(source, arcname=f"{top}/upstream", filter=lambda entry: None if "/.git/" in entry.name or entry.name.endswith("/.git") else entry)
        for path in recipes + patches:
            path = path.resolve()
            relative = path.relative_to(ROOT) if path.is_relative_to(ROOT) else Path(path.name)
            output.add(path, arcname=f"{top}/fusecraft/{relative}")
            materials[str(relative)] = hashlib.sha256(path.read_bytes()).hexdigest()
    license_dir = destination / "licenses"
    license_dir.mkdir(exist_ok=True)
    for relative in (Path("COPYING"), Path("tgt-vvp/COPYING.lesser")):
        shutil.copy2(source / relative, license_dir / relative.name)
    manifest = {
        "name": "Icarus Verilog", "version": VERSION, "commit": COMMIT,
        "upstream": URL, "upstream_sha256": SHA256,
        "sources": archive.name,
        "sources_sha256": hashlib.sha256(archive.read_bytes()).hexdigest(),
        "build_materials": materials,
    }
    (destination / "source-manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    return archive
