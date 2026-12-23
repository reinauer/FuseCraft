#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Reject fuse plot records that ask for an unreasonable number of line feeds.

The line feed counts of plot records are 32-bit library values. A damaged
library must stop with a library error instead of writing billions of lines;
counts up to the limit still work.
"""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from devlang import binary, catalog

LIMIT = 0x100       # PLOT_MAX_NEWLINES in src/cupl/doc.c


def record(op, a=0, b=0, c=0, d=0, text='', group=1):
    return (text.encode().ljust(9, b'\0') +
            struct.pack('<BBIIII', op, group, a, b, c, d))


def program(setup=(), line=()):
    return ([record(9, group=0), *setup, record(3, b=1, c=1), *line,
             record(4, text='pass'), record(8, a=1, c=1)])


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    entry = next(e for e in catalog.entries(library.read_bytes())
                 if e['name'] == 'g22v10')
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    huge = 0xffffffff
    cases = [
        # (name, program, accepted, newlines expected in the plot)
        ('setup-feeds', program(setup=[record(10, a=huge)]), False, 0),
        ('line-feeds', program(line=[record(10, a=huge)]), False, 0),
        ('misplaced-feeds', program(line=[record(15, a=1, c=huge)]), False, 0),
        ('line-feeds-limit', program(line=[record(10, a=LIMIT)]), True, LIMIT),
        ('line-feeds-over', program(line=[record(10, a=LIMIT + 1)]), False, 0),
        ('misplaced-limit', program(line=[record(15, a=1, c=LIMIT)]), True, 0),
    ]
    exe = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')
    with tempfile.TemporaryDirectory(prefix='cupl-plot-bounds-') as tmp:
        root = Path(tmp)
        for name, records, accepted, feeds in cases:
            work = root / name
            work.mkdir()
            sections = catalog.records(entry['image'])
            sections[8] = records
            (work / 'custom.dl').write_bytes(catalog.pack_library([
                dict(entry, image=binary.image(sections))]))
            (work / 'test.pld').write_text(
                'Name test;Device g22v10;Pin 2=a;Pin 23=y;y=a;')
            result = subprocess.run(
                [str(exe), '-jfm0', '-u', str(work / 'custom.dl'), 'test.pld'],
                cwd=work, env=env, capture_output=True, text=True, timeout=30)
            output = result.stdout + result.stderr
            if not accepted:
                assert result.returncode != 0, (name, output)
                assert 'library' in output.lower(), (name, output)
                continue
            assert result.returncode == 0, (name, output)
            plot = (work / 'test.doc').read_text().split('Fuse Plot', 1)[1]
            assert 'pass' in plot, (name, plot)
            if feeds:
                assert '\n' * feeds in plot, (name, 'line feeds missing')
    print(f'PASS: {len(cases)} plot line feed cases')


if __name__ == '__main__':
    main()
