#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The ATF150x fitter gives up on a design that does not fit in bounded time.

The input is the multiplied-out sum of products of a 13-input parity and of
a multiplexer between a 12-input parity and an input (6145 product terms),
as cupl writes it when it multiplies out every XOR.  The design needs far
more than the 32 macrocells of the ATF1502.  The fitter tries the factored
versions of the design, for area and for speed, in two passes.  The
factorisation for speed splits the design into some 1500 functions; putting
them back together took one minimisation of a function of 1025 product
terms per function and kept the fitter busy for hours.  It must now report
"Design does not fit" within the time limit of the test, in both modes.

The 12-input version of the same design fits the ATF1502 after
factorisation; it must still fit.

    fit150x_no_fit_time.py BIN_DIR
"""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

TIME_LIMIT = 60


def parity_tt2(n):
    """y = i0 $ ... $ i(n-1); z = en & (i1 $ ... $ i(n-1)) # !en & i0, active low"""
    names = ['en'] + ['i%d' % k for k in range(n)]
    rows = []
    for bits in itertools.product('01', repeat=n):
        if bits.count('1') % 2 == 1:
            rows.append('-' + ''.join(bits) + ' 10')
    for bits in itertools.product('01', repeat=n - 1):
        if bits.count('1') % 2 == 1:
            rows.append('1-' + ''.join(bits) + ' 01')
    rows.append('01' + '-' * (n - 1) + ' 01')
    return ('.i %d\n.o 2\n.type f\n.ilb %s\n.ob y z-\n.phase 11\n.p %d\n%s\n.e\n'
            % (n + 1, ' '.join(names), len(rows), '\n'.join(rows)))


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    checks = 0
    with tempfile.TemporaryDirectory(prefix='fit150x-no-fit-time-') as tmp:
        root = Path(tmp)
        empty = root / 'empty'
        empty.mkdir()
        for n, fits in ((12, True), (13, False)):
            for mode in ('legacy', 'extended'):
                work = root / ('p%d-%s' % (n, mode))
                work.mkdir()
                (work / 'p.tt2').write_text(parity_tt2(n))
                env = dict(os.environ, FITTERDIR=str(empty), LIBCUPL=str(library),
                           FUSECRAFT_FIT150X_MODE=mode)
                start = time.monotonic()
                try:
                    r = subprocess.run([str(bindir / ('fit1502' + suffix)), '-i', 'p.tt2',
                                        '-CUPL', '-dev', 'P1502C44', '-JTAG', 'OFF'],
                                       cwd=work, env=env, capture_output=True, text=True,
                                       timeout=TIME_LIMIT)
                except subprocess.TimeoutExpired:
                    sys.exit('FAIL: %d-input parity (%s mode) still running after %d s'
                             % (n, mode, TIME_LIMIT))
                elapsed = time.monotonic() - start
                output = r.stdout + r.stderr
                assert 'INTERNAL ERROR' not in output, output
                if fits:
                    assert r.returncode == 0 and 'Design fits successfully' in output, output
                else:
                    assert r.returncode != 0 and 'Design does not fit' in output, output
                print('%d-input parity, %s mode: %s in %.1f s'
                      % (n, mode, 'fits' if fits else 'does not fit', elapsed))
                checks += 1
    print('PASS %d' % checks)


if __name__ == '__main__':
    main()
