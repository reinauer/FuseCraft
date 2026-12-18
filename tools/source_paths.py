#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Find the path of the source tree in installed or packaged programs.

LinCUPL and LinSim run from their build tree may look in the source tree;
they read its path from <program>.source-tree beside them
(src/gui/common/source_tree.cmake).  Installed or packaged, no program may
hold the build machine's path, as 8-bit text or as the UTF-16 of a
QStringLiteral, and no such file may be beside them.

The one other way in is __FILE__, which espresso's fail() prints
(third_party/espresso, and OpenMACHXL's copy).  GCC and Clang builds without
debug information map the source and build trees to "." (CMakeLists.txt,
LINCUPL_FILE_PREFIX_MAP); MSVC cannot, so there the programs that link
espresso (ESPRESSO_PROGRAMS) hold the path.

Usage: source_paths.py [--skip-espresso] DIRECTORY [SOURCE_ROOT...]
       (checks every file in DIRECTORY; default root: this checkout; exit
       status 1 when any holds it)
"""
import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]

# Programs that print __FILE__ through espresso's fail().
ESPRESSO_PROGRAMS = ("cupl", "xc95fit", "max7fit", "machfitr")


def spellings(*roots):
    """The roots (default: this checkout) as given, made absolute and with
    links resolved, as UTF-8 and UTF-16 bytes."""
    found = set()
    for root in roots or (Path(__file__).parents[1],):
        if not str(root):
            continue
        for text in (str(root), os.path.abspath(root), str(Path(root).resolve())):
            if len(text.rstrip("/\\")) > 3:
                found.update((text.encode(), text.encode("utf-16-le")))
    return sorted(found)


def find(directory, roots, skip=()):
    """The files in `directory` that contain one of `roots` (bytes), other
    than the programs named in `skip` (with or without .exe), and any
    .source-tree file there."""
    directory = Path(directory)
    hits = sorted(path.name for path in directory.glob("*.source-tree"))
    for path in sorted(directory.iterdir()):
        if path.name in hits or not path.is_file() or path.is_symlink():
            continue
        if path.name in skip or (path.suffix.lower() == ".exe" and path.stem in skip):
            continue
        data = path.read_bytes()
        if any(root in data for root in roots):
            hits.append(path.name)
    return hits


def main():
    arguments = sys.argv[1:]
    skip = ()
    if arguments[:1] == ["--skip-espresso"]:
        skip, arguments = ESPRESSO_PROGRAMS, arguments[1:]
    if not arguments:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    hits = find(arguments[0], spellings(*arguments[1:]), skip)
    for hit in hits:
        print(hit)
    return 1 if hits else 0


if __name__ == "__main__":
    sys.exit(main())
