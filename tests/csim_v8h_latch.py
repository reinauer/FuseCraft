#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Drive PALCE16V8HD input latches through transparent and held states."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from csim_jed import vector_lines
from defects import fuses


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    mapping = [2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
               16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]
    inputs = {
        'hms': [2, 3, 4, 5, 6, 7, 8, 9],
        'hma': [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 22, 20, 19, 16, 15, 14],
        'hs': [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 23, 22, 20, 15, 14, 13],
    }
    checks = 0
    with tempfile.TemporaryDirectory(prefix='csim-v8h-latch-') as tmp:
        root = Path(tmp)

        def run(tool, args, directory, expected=0):
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=directory,
                               env=env, capture_output=True, text=True, timeout=20)
            diagnostic = p.stdout + p.stderr
            assert p.returncode == expected, (directory.name, args, diagnostic)
            return diagnostic

        for mode, pins in inputs.items():
            for lcc in (False, True):
                physical = lambda p: mapping[p - 1] if lcc else p
                device = 'g16v8' + mode + ('lcc' if lcc else '')
                feedback = [23, 22, 20, 19, 16, 15, 14, 13] if mode == 'hms' else [p for p in pins if p > 10]
                paths = [(p, 'lq') for p in pins] + [(p, 'iol') for p in feedback]
                for pin, extension in paths:
                    for inverted in (False, True):
                        directory = root / f'{device}-{pin}-{extension}-{inverted}'
                        directory.mkdir()
                        output = 22 if pin == 23 else 23
                        name = '!q' if inverted else 'q'
                        data = 'le' if pin == 4 else 'a'
                        source = f'Name test; Device {device}; '
                        if pin != 4:
                            source += f'pin {physical(pin)}=a; '
                        source += (f'pin {physical(4)}=le; pin {physical(output)}={name}; '
                                   f'q={data}.{extension};\n')
                        if extension == 'iol':
                            source += f'pin {physical(2)}=din; a=din;\n'
                            if mode != 'hs':
                                source += "a.oe='b'1;\n"
                        if mode != 'hs':
                            source += "q.oe='b'1;\n"
                        (directory / 'test.pld').write_text(source)
                        run('cupl', ['-jaxm1', '-u', library, 'test.pld'], directory)
                        bits = fuses(directory / 'test.jed')
                        assert len(bits) == 2226
                        if 2 <= pin <= 9:
                            assert bits[2194 + pin - 2] == 0
                        # Each latch acquires both values with LE high, then
                        # holds them while the external input changes at LE low.
                        events = [(0, 1, 0), (1, 0, 0), (1, 1, 1),
                                  (0, 0, 1), (0, 1, 0), (1, 1, 1)]
                        if pin == 4:
                            events = [(1, 1, 1), (0, 0, 1), (1, 1, 1), (0, 0, 1)]
                        order = f'{"a," if pin != 4 else ""}le,{name}'
                        vectors = [f'{str(a) if pin != 4 else ""}{le}{"LH"[value ^ inverted]}'
                                   for a, le, value in events]
                        if extension == 'iol':
                            order = f'din,le,a,{name}'
                            vectors = [f'{a}{le}{"LH"[a]}{"LH"[value ^ inverted]}'
                                       for a, le, value in events]
                        si = directory / 'test.si'
                        si.write_text(f'ORDER:{order};\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                        for flags in ('-l', '-fl'):
                            run('csim', [flags, '-u', library, 'test'], directory)
                            assert len(vector_lines((directory / 'test.so').read_text())) == len(events)
                        vectors[1] = vectors[1][:-1] + 'LH'[events[1][2] ^ 1 ^ inverted]
                        si.write_text(f'ORDER:{order};\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                        for flags in ('-l', '-fl'):
                            diagnostic = run('csim', [flags, '-u', library, 'test'], directory, 1)
                            assert 'for q' in diagnostic, diagnostic
                        checks += 1
    print(f'PASS: {checks} input-latch traces in ABS and JEDEC modes with wrong-value controls')


if __name__ == '__main__':
    main()
