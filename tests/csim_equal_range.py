#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""An ORDER range with equal ends ("y2..2") names one signal.

The original csim counted from first + 1 through the whole int range there
and hung; FuseCraft treats the range as its first name alone.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    # A fixed time: the listings of two runs are compared, CREATED line included.
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent), SOURCE_DATE_EPOCH='1700000000')
    env.pop('LIBCUPL', None)
    with tempfile.TemporaryDirectory(prefix='csim-equal-range-') as tmp:
        work = Path(tmp)

        def run(tool, args, code=0):
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            assert p.returncode == code, (tool, args, p.returncode, p.stdout, p.stderr)
            assert 'runtime error:' not in p.stderr and 'Sanitizer' not in p.stderr, p.stderr
            return p.stdout

        (work / 'test.pld').write_text(
            'Name test; Device g16v8;\n'
            'pin 2 = a1; pin 3 = a2; pin 18 = y1; pin 19 = y2;\n'
            'y1 = a1 & a2; y2 = a1 # a2;\n')
        run('cupl', ['-jax', '-u', library, 'test.pld'])

        def simulate(order, vectors, code=0):
            (work / 'test.si').write_text(
                'Name test; Device g16v8;\nORDER: ' + order + ';\nVECTORS:\n'
                + '\n'.join(vectors) + '\n')
            out = run('csim', ['-l', '-u', library, 'test'], code)
            return out, (work / 'test.so').read_bytes()

        vectors = ['00LL', '01LH', '10LH', '11HH']
        _, plain = simulate('a1, a2, y1, y2', vectors)
        _, ranged = simulate('a1..1, a2..2, y1..1, y2..2', vectors)
        assert ranged.replace(b'a1..1, a2..2, y1..1, y2..2', b'a1, a2, y1, y2') == plain, \
            (plain, ranged)
        # Mixed with an ordinary range, and a failing vector still fails.
        _, mixed = simulate('a1..2, y1..1, y2..2', vectors)
        assert b'y2' in mixed
        out, _ = simulate('a1..1, a2, y1, y2..2', ['00LL', '01LL'], 1)
        assert 'user expected' in out, out
    print('PASS: equal-ended ORDER ranges')


if __name__ == '__main__':
    main()
