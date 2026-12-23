#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Exercise plot counter wraparound and full-width signed branch offsets."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from devlang import binary, catalog


def record(op, a=0, b=0, c=0, d=0, text='', group=1):
    return (text.encode().ljust(9, b'\0') +
            struct.pack('<BBIIII', op, group, a, b, c, d))


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    entry = next(e for e in catalog.entries(library.read_bytes())
                 if e['name'] == 'g22v10')
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    programs = [
        ('counter', [
            record(9, group=0), record(3, b=1, c=1),
            # The first line sets the counter to INT32_MIN; decrementing
            # it must wrap to INT32_MAX. The next line sets it to 1 so
            # this checks the boundary without billions of iterations.
            record(20, a=1, d=2), record(14, b=0x80000000),
            record(20, a=1, b=1, d=1), record(14, b=1),
            record(4, text='pass'), record(8, a=1, c=1, d=1),
        ], 2),
    ]
    for op in (18, 20):
        for offset in (0x7fffffff, 0x7ffffffd, 0x80000000):
            programs.append((f'branch-{op}-{offset:x}', [
                record(9, group=0), record(3, b=1, c=1),
                # These taken branches leave the program. The target
                # and the following increment must not overflow first.
                record(op, a=1, b=1, d=offset),
                record(4, text='pass'), record(8, a=1, c=1),
            ], 0))
    with tempfile.TemporaryDirectory(prefix='fuse-plot-arithmetic-') as tmp:
        root = Path(tmp)
        for name, program, expected in programs:
            work = root / name
            work.mkdir()
            sections = catalog.records(entry['image'])
            sections[8] = program
            custom = work / 'custom.dl'
            custom.write_bytes(catalog.pack_library([
                dict(entry, image=binary.image(sections))]))
            (work / 'test.pld').write_text(
                'Name test;Device g22v10;Pin 2=a;Pin 23=y;y=a;')
            exe = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')
            result = subprocess.run(
                [str(exe), '-jfm0', '-u', str(custom), 'test.pld'],
                cwd=work, env=env, capture_output=True, text=True, timeout=10)
            assert result.returncode == 0, (name, result.stdout, result.stderr)
            plot = (work / 'test.doc').read_text().split('Fuse Plot', 1)[1]
            assert plot.count('pass') == expected, (name, plot)
    print(f'PASS: plot counter wraparound and {len(programs) - 1} branch limits')


if __name__ == '__main__':
    main()
