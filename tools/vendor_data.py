#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Find WinCUPL files in a FuseCraft package.

wincupl-extract-data copies files of Microchip's WinCUPL installer into
share/fusecraft for the regression tests that compare against them.  They
are not FuseCraft's and must never be packaged.  This module names them and
finds them in a directory, a .zip or a .tar.gz:

  - by name: every file the extractor writes under a fixed name
    (Atmel.dl, cupl.dl, Atmel.cat, CuplErr.txt, ...), in any letter case;
  - by place: anything in an Examples/Atmel directory;
  - by content: when the extracted files are present in share/fusecraft of
    this checkout, any file with the same bytes as one of them, whatever
    it is called.

Usage: vendor_data.py PACKAGE...   (exit status 1 when any is found)
"""
import hashlib
import os
from pathlib import Path, PurePosixPath
import sys
import tarfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
EXTRACTOR = ROOT / "wincupl-extract-data"


def extracted_names():
    """The paths, relative to share/fusecraft, of the files the extractor
    writes under fixed names, read from its own table."""
    namespace = {"__name__": "wincupl_extract_data", "__file__": str(EXTRACTOR)}
    exec(compile(EXTRACTOR.read_text(), str(EXTRACTOR), "exec"), namespace)
    return [PurePosixPath(dest.replace(os.sep, "/")) for dest, _ in namespace["CORE_FILE_MAP"]]


NAMES = {path.name.lower() for path in extracted_names()}


def in_examples(path):
    parts = [part.lower() for part in PurePosixPath(path).parts]
    return any(a == "examples" and b == "atmel" for a, b in zip(parts, parts[1:]))


def local_digests(share=None):
    """SHA-256 of the extracted files present in this checkout, by size."""
    if share is None:
        # Files extracted before the rename are in share/lincupl.
        share = ROOT / "share/fusecraft"
        if not share.is_dir():
            share = ROOT / "share/lincupl"
    digests = {}
    if not share.is_dir():
        return digests
    for relative in extracted_names():
        path = share / relative
        data = path.read_bytes() if path.is_file() else b""
        if data:
            digests.setdefault(len(data), set()).add(hashlib.sha256(data).hexdigest())
    examples = share / "Examples/Atmel"
    if examples.is_dir():
        for path in examples.iterdir():
            data = path.read_bytes() if path.is_file() else b""
            if data:
                digests.setdefault(len(data), set()).add(hashlib.sha256(data).hexdigest())
    return digests


def entries(package):
    """(relative path, size, reader) for every file in a package."""
    package = Path(package)
    if package.is_dir():
        for directory, _, files in os.walk(package):
            for name in files:
                path = Path(directory) / name
                if path.is_symlink() or not path.is_file():
                    continue
                yield (path.relative_to(package).as_posix(), path.stat().st_size,
                       lambda path=path: path.read_bytes())
    elif zipfile.is_zipfile(package):
        archive = zipfile.ZipFile(package)
        for info in archive.infolist():
            if not info.is_dir():
                yield info.filename, info.file_size, lambda info=info: archive.read(info)
    else:
        archive = tarfile.open(package)
        for member in archive.getmembers():
            if member.isfile():
                yield (member.name, member.size,
                       lambda member=member: archive.extractfile(member).read())


def find(package, digests=None):
    """The files of `package` that come from WinCUPL, with the reason."""
    if digests is None:
        digests = local_digests()
    found = []
    for path, size, read in entries(package):
        if PurePosixPath(path).name.lower() in NAMES:
            found.append((path, "WinCUPL file name"))
        elif in_examples(path):
            found.append((path, "WinCUPL example directory"))
        elif size in digests and hashlib.sha256(read()).hexdigest() in digests[size]:
            found.append((path, "same bytes as an extracted WinCUPL file"))
    return found


def main(arguments):
    if not arguments:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    digests = local_digests()
    status = 0
    for package in arguments:
        found = find(package, digests)
        for path, reason in found:
            print(f"{package}: {path}: {reason}", file=sys.stderr)
        if found:
            status = 1
        else:
            checked = "names, places and contents" if digests else "names and places"
            print(f"{package}: no WinCUPL files ({checked} checked)")
    return status


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
