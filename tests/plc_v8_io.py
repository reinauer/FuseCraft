#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PLC feedback must preserve a driven I/O rather than select input-only."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from defects import fuses
from plc_v8_feedback import feedback_output


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='plc-io-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for family, suffix, mc, low, inverse, driven in itertools.product(
                (16, 18, 20), ('', 'd', 's'), range(8), (0, 1), (0, 1), (False, True)):
            width, last = (44, 22) if family == 20 else (36, 19)
            other = (mc + 1) % 8
            name = f'f{family}v8' + ('z' if family == 18 else '') + suffix
            text = (f'Name test;Device {name};pin 2=a;pin 3=en;'
                    f'pin {last-mc}={"!" if low else ""}q;pin {last-other}=obs;'
                    f'obs={"!" if inverse else ""}q;')
            if driven:
                text += 'q=a;q.oe=en;'
            (work / 'test.pld').write_text(text)
            run('cupl', ['-jaxm0', '-u', library, 'test.pld'])
            bits = fuses(work / 'test.jed')
            mode = width*72 + 8 + 2*mc
            # PLC18 may instead use bidirectional mode with a false OE.
            # Both representations must leave the input's driver off.
            if family == 18 and not driven and bits[mode:mode+2] == [0, 0]:
                direction = bits[mc*9*width:(mc*9+1)*width]
                assert any(direction[c] == direction[c+1] == 0 for c in range(0, width, 2))
            else:
                expected = [0, 0] if driven else [0, 1]
                assert bits[mode:mode+2] == expected, (name, mc, driven, bits[mode:mode+2])
            column = 4*mc + (6 if family == 20 else 2)
            for physical in (0, 1):
                assert feedback_output(bits, width, other, column, physical) == physical ^ low ^ inverse
                checks += 1
            # Check both the driven value and an external pad value while
            # the driver is disabled. The observer sees the logical q.
            vectors = []
            for a, en, external in itertools.product((0, 1), repeat=3):
                q = a if driven and en else external
                shown = 'LH'[q] if driven and en else str(q)
                vectors.append(f'{a}{en}' + shown + 'LH'[q ^ inverse])
            header = 'ORDER:a,en,q,obs;\nVECTORS:\n'
            for flag in ('-l', '-fl'):
                (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                result = run('csim', [flag, '-u', library, 'test'])
                assert len(re.findall(r'^\d{4}:', result, re.M)) == len(vectors)
                wrong = vectors.copy()
                wrong[-1] = wrong[-1][:-1] + 'LH'[1-q ^ inverse]
                (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', [flag, '-u', library, 'test'], 1)
    print(f'PASS: {checks} PLC I/O mode and feedback checks')


if __name__ == '__main__':
    main()
