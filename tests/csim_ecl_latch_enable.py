#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Dedicated ECL latch enables follow data low and hold it high."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile

# National 1986 Programmable Logic Design Guide, pp. 469, 470, 477, 479.
OUTPUTS = [21, 4, 20, 5, 18, 7, 17, 8]
INPUTS = [2, 3, 10, 11, 14, 15, 22, 23]
MAP = [0, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
       16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]
NAMES = ['p1016ld8', 'p1016ld4lcc', 'p1016ld8lcc', 'plsi1016ld4']


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='ecl-latch-enable-') as temp:
        work = Path(temp)
        archive = work / 'archive.dl'
        archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', NAMES, hardware=False))

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name, lib in itertools.product(NAMES, (library, archive)):
            mapping = MAP if name.endswith('lcc') else list(range(25))
            outputs = [20, 5, 18, 7] if '4' in name else OUTPUTS
            for pin, source in itertools.product(outputs, INPUTS):
                body = (f'Name test;Device {name};pin {mapping[9]}=left;'
                        f'pin {mapping[16]}=right;pin {mapping[13]}=mask;'
                        f'pin {mapping[source]}=a;pin {mapping[pin]}=q;q.l=a;')
                (work / 'test.pld').write_text(body.replace(';', ';\n'))
                run('cupl', ['-am0', '-u', lib, 'test.pld'])
                # Start by opening the latch with data zero: no assumed
                # reset, startup value, polarity or output-mask behavior.
                own, other = ('left', 'right') if pin in (4, 5, 7, 8) else ('right', 'left')
                events = [(0, 1, 0, 'L'), (0, 1, 1, 'H'), (0, 1, 0, 'L'),
                          (1, 1, 0, 'L'), (1, 1, 1, 'L'), (1, 0, 1, 'L'),
                          (0, 0, 1, 'H'), (0, 0, 0, 'L')]
                rows = []
                for local, remote, data, expected in events:
                    values = {own: local, other: remote}
                    rows.append(f'{values["left"]}{values["right"]}0{data}{expected}')
                header = 'ORDER:left,right,mask,a,q;\nVECTORS:\n'
                (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
                run('csim', ['-l', '-u', lib, 'test'])
                rows[-1] = rows[-1][:-1] + 'H'
                (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
                assert 'user expected' in run('csim', ['-l', '-u', lib, 'test'], 1)
                designs += 1
    print(f'PASS: {designs} ECL latch designs and {checks} enable checks')


if __name__ == '__main__':
    main()
