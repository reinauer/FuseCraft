#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""An active-high master reset clears every LCC ECL latch while its gate varies."""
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
        archive = work / 'archive.dl'
        archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', ['p1016ld4lcc', 'p1016ld8lcc'], hardware=False))
        for lib, name in ((lib, name) for lib in (library, archive)
                          for name in ('p1016ld4lcc', 'p1016ld8lcc')):
            outputs = (24, 6, 21, 9) if name == 'p1016ld4lcc' else (25, 5, 24, 6, 21, 9, 20, 10)
            for pin in outputs:
                body = (f'Name test;Device {name};pin 2=r;pin 11=left;pin 19=right;'
                        f'pin 16=mask;pin 3=a;pin {pin}=q;q.l=a;')
                (work / 'test.pld').write_text(body.replace(';', ';\n'))
                # National 1986 pp469-470: MR overrides both latch enables.
                # All assertions apply MR high, without assuming startup
                # or relying on the independent latch-enable convention.
                vectors = ['10000L', '10001L', '10101L', '11001L', '11101L']
                header = 'ORDER:r,left,right,mask,a,q;\nVECTORS:\n'
                (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                for tool, flags in [('cupl', ['-am0', '-u', lib, 'test.pld']),
                                    ('csim', ['-l', '-u', lib, 'test'])]:
                    p = subprocess.run([str(bindir / (tool + ('.exe' if os.name == 'nt' else ''))),
                                        *map(str, flags)], cwd=work, env=env, capture_output=True, text=True)
                    checks += 1
                    assert p.returncode == 0, (pin, p.stdout, p.stderr)
                vectors[-1] = vectors[-1][:-1] + 'H'
                (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                p = subprocess.run([str(bindir / ('csim.exe' if os.name == 'nt' else 'csim')),
                                    '-l', '-u', str(lib), 'test'], cwd=work, env=env,
                                   capture_output=True, text=True)
                checks += 1
                assert p.returncode == 1 and 'user expected' in p.stdout, (pin, p.stdout, p.stderr)
    print(f'PASS: {checks} LCC ECL latch master-reset checks across both libraries')


if __name__ == '__main__':
    main()
