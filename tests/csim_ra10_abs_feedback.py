#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""RA10 feedback reads the physical pad for ordinary and explicit references."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_ra10_bypass import PACKAGES
from defects import fuses


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='ra10-abs-feedback-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name, mc, low, inverse in itertools.product(PACKAGES, range(10), (0, 1), (0, 1)):
            pin = lambda p: PACKAGES[name][p]
            images = []
            for reference in ('ordinary', 'io', 'both'):
                text = (f'Name test;Device {name};pin {pin(1)}=pl;pin {pin(2)}=a;'
                        f'pin {pin(3)}=clk;pin {pin(4)}=en;pin {pin(5)}=reset;'
                        f'pin {pin(6)}=preset;pin {pin(13)}=off;'
                        f'pin {pin(23-mc)}={"!" if low else ""}q;'
                        f'pin {pin(23-(mc+1)%10)}=f;q.d={"!" if inverse else ""}a;'
                        'q.ck=clk;q.oe=en;q.ar=reset;q.ap=preset;'
                        f'f=q{".io" if reference == "io" else ""};')
                if reference == 'both':
                    text += f'pin {pin(23-(mc+2)%10)}=g;g=q.io;'
                (work / 'test.pld').write_text(text.replace(';', ';\n'))
                run('cupl', ['-jaxm0', '-u', library, 'test.pld'])
                if reference != 'both':
                    images.append(fuses(work / 'test.jed'))
                vectors = []
                state = 0

                def normal(clock='0', a=0, en=1, reset=0, preset=0, external=None):
                    nonlocal state
                    if reset and preset:
                        state = None
                    elif reset:
                        state = 0
                    elif preset:
                        state = 1
                    elif clock == 'C':
                        state = 1 ^ a ^ inverse ^ low
                    logical = a ^ inverse if reset and preset else (
                        None if state is None else 1 ^ state ^ low)
                    if en:
                        q = feedback = 'X' if logical is None else 'LH'[logical]
                    elif external is None:
                        q, feedback = 'Z', 'X'
                    else:
                        q, feedback = str(external), 'LH'[external]
                    vectors.append(f'1{clock}{a}{en}{reset}{preset}0'+q+feedback*(2 if reference == 'both' else 1))

                # Independent register data, pad levels and declaration polarity.
                normal()
                for a in (0, 1):
                    normal('C', a)
                    normal(a=a, en=0)
                    normal(a=a, en=0, external=0)
                    normal(a=a, en=0, external=1)
                    normal(a=a, en=0)
                    normal(a=a)
                # Asynchronous controls change Q even while its pad is released.
                normal(en=0, preset=1)
                normal()
                normal(en=0, reset=1, external=0)
                normal(en=0, external=1)
                normal()
                # Bypass exposes D at the pad while stored Q is unknown.
                normal(a=0, reset=1, preset=1)
                normal(a=1, reset=1, preset=1)
                normal()
                normal(en=0, external=0)
                normal(en=0, external=1)
                normal(reset=1)
                # PL loads raw Q through the inverted pad, independently of
                # XOR polarity. Preload vectors use physical input levels.
                for raw in (0, 1):
                    state = raw
                    vectors.append('0000001'+str(1-raw)+'X'*(2 if reference == 'both' else 1))
                    normal(en=0)
                    normal()
                    normal(en=0, external=raw)
                    normal()
                normal('C', 0)
                names = ['pl', 'clk', 'a', 'en', 'reset', 'preset', 'off', 'q', 'f']
                if reference == 'both':
                    names.append('g')
                header = 'ORDER:'+','.join(names)+';\nVECTORS:\n'
                si = work / 'test.si'
                for flag in ('-l', '-fl'):
                    si.write_text(header+'\n'.join(vectors)+'\n')
                    output = run('csim', [flag, '-u', library, 'test'])
                    rows = re.findall(r'^\d{4}:\s*(.*?)\s*$', output, re.M)
                    assert len(rows) == len(vectors), (name, reference, output)
                    width = 3 if reference == 'both' else 2
                    for row, vector in zip(rows, vectors):
                        if vector[0] == '1':
                            # X expectations are don't-cares to csim; check
                            # explicitly that released feedback is unknown.
                            assert re.sub(r'\s+', '', row).endswith(vector[-width:]), (
                                name, mc, low, inverse, reference, flag, row, vector)
                    # Floating feedback cannot be accepted as either known level.
                    for value in ('L', 'H'):
                        wrong = vectors.copy()
                        wrong[2] = wrong[2][:-1]+value
                        si.write_text(header+'\n'.join(wrong)+'\n')
                        assert 'user expected' in run('csim', [flag, '-u', library, 'test'], 1)
            assert images[0] == images[1], (name, mc, low, inverse)
    print(f'PASS: {checks} RA10 named physical feedback checks')


if __name__ == '__main__':
    main()
