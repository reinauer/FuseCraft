#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Master reset clears physical ECL state before declaration polarity."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='ecl-latch-reset-') as temp:
        work = Path(temp)
        names = ['p1016ld8', 'p1016ld4lcc', 'p1016ld8lcc',
                 'p1016rd4', 'p1016rd4lcc', 'p1016rd8lcc', 'plsi1016ld4']
        archive = work / 'archive.dl'
        archive.write_bytes(devcompile.compile_directory(
            ROOT / 'devices', names, hardware=False))
        for lib, name in itertools.product((library, archive), names):
            mapping = ([0, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
                        16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]
                       if name.endswith('lcc') else list(range(25)))
            outputs = [20, 5, 18, 7] if '4' in name else [21, 4, 20, 5, 18, 7, 17, 8]
            r, left, right, mask, data = [mapping[p] for p in (1, 9, 16, 13, 2)]
            extension = 'l' if 'ld' in name else 'd'
            for pin, low in itertools.product(outputs, (0, 1)):
                body = (f'Name test;Device {name};pin {r}=r;pin {left}=left;pin {right}=right;'
                        f'pin {mask}=mask;pin {data}=a;pin {mapping[pin]}={"!" if low else ""}q;q.{extension}=a;')
                (work / 'test.pld').write_text(body.replace(';', ';\n'))
                # National 1986 pp469-470: MR overrides clocks and enables.
                # All assertions apply MR high, without assuming startup
                # or relying on the independent latch-enable convention.
                vectors = [v + 'LH'[low] for v in ('10000', '10001', '10101', '11001', '11101')]
                header = 'ORDER:r,left,right,mask,a,q;\nVECTORS:\n'
                (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                for tool, flags in [('cupl', ['-am0', '-u', lib, 'test.pld']),
                                    ('csim', ['-l', '-u', lib, 'test'])]:
                    p = subprocess.run([str(bindir / (tool + ('.exe' if os.name == 'nt' else ''))),
                                        *map(str, flags)], cwd=work, env=env, capture_output=True, text=True)
                    checks += 1
                    assert p.returncode == 0, (pin, p.stdout, p.stderr)
                vectors[-1] = vectors[-1][:-1] + 'LH'[1 ^ low]
                (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                p = subprocess.run([str(bindir / ('csim.exe' if os.name == 'nt' else 'csim')),
                                    '-l', '-u', str(lib), 'test'], cwd=work, env=env,
                                   capture_output=True, text=True)
                checks += 1
                assert p.returncode == 1 and 'user expected' in p.stdout, (pin, p.stdout, p.stderr)
    print(f'PASS: {checks} ECL pre-storage polarity checks across both libraries')


if __name__ == '__main__':
    main()
