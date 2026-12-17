#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Find the path of the source tree in packaged GUI programs.

LinCUPL and LinSim run from their build tree may look in the source tree;
they read its path from <program>.source-tree beside them
(src/gui/common/source_tree.cmake).  Installed or packaged, they must
neither hold the build machine's path, as 8-bit text or as the UTF-16 of a
QStringLiteral, nor have such a file beside them.

Usage: source_paths.py DIRECTORY [SOURCE_ROOT...]
       (checks DIRECTORY/lincupl[.exe] and linsim[.exe]; default root: this
       checkout; exit status 1 when any is found)
"""
import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]


GUI_PROGRAMS = ("lincupl", "linsim")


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


def find(directory, roots):
    """The GUI programs in `directory` that contain one of `roots` (bytes),
    and any .source-tree file beside them."""
    directory = Path(directory)
    hits = sorted(path.name for path in directory.glob("*.source-tree"))
    for name in GUI_PROGRAMS:
        for path in (directory / name, directory / (name + ".exe")):
            if path.is_file() and any(root in path.read_bytes() for root in roots):
                hits.append(path.name)
    return hits


def main():
    if len(sys.argv) < 2:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    hits = find(sys.argv[1], spellings(*sys.argv[2:]))
    for hit in hits:
        print(hit)
    return 1 if hits else 0


if __name__ == "__main__":
    sys.exit(main())
