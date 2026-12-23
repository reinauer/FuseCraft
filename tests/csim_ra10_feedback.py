#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""RA10 feedback follows the physical pad when its output is disabled."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from csim_ra10_bypass import PACKAGES


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='ra10-feedback-') as temp:
        work = Path(temp)
        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name, mc, inverse in itertools.product(PACKAGES, range(10), (0,1)):
            pin = lambda p: PACKAGES[name][p]
            observer = (mc+1)%10
            (work / 'test.pld').write_text((f'Name test;Device {name};pin {pin(2)}=a;'
                f'pin {pin(3)}=clk;pin {pin(4)}=en;pin {pin(13)}=disable;'
                f'pin {pin(23-mc)}=q;pin {pin(23-observer)}=f;'
                f'q.d={"!" if inverse else ""}a;q.ck=clk;q.oe=en;f=q.io;').replace(';',';\n'))
            run('cupl', ['-jaxm0','-u',library,'test.pld'])
            vectors = []
            for a in (0,1,0):
                level = 'LH'[a ^ inverse]
                vectors += [f'C{a}10{level}{level}', f'0{a}00ZX',
                            f'0{a}000L', f'0{a}001H', f'0{a}00ZX',
                            f'0{a}10{level}{level}']
            header = 'ORDER:clk,a,en,disable,q,f;\nVECTORS:\n'
            si = work / 'test.si'
            for flag in ('-l', '-fl'):
                si.write_text(header + '\n'.join(vectors) + '\n')
                run('csim', [flag,'-u',library,'test'])
                for known in ('L','H'):
                    wrong = vectors.copy()
                    wrong[1] = wrong[1][:-1]+known
                    si.write_text(header+'\n'.join(wrong)+'\n')
                    assert 'user expected' in run('csim', [flag,'-u',library,'test'],1)
    print(f'PASS: {checks} RA10 physical feedback checks')


if __name__ == '__main__':
    main()
