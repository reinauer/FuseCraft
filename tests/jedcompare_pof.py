#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, FuseCraft team
"""jedcompare's default (combinational) check reads POF files.

The truth tables of the default check come from the JEDEC reader of csim
-f, which reads no POF; --sequential and --registers read maps through
the sequential reader, which does. A map that the truth tables cannot
read at all is read as those modes read it, and both maps are proven
by input cubes, as --wide proves them.

A combinational design is fitted for an EPM7032S (a POF, by max7fit)
and, with the pins max7fit chose, for an ATF1502AS (a JEDEC file). The
default check proves the POF equivalent to itself and to the JEDEC
file, in either order; it finds a difference against the fit of a
changed design, and a POF with a register is inconclusive (the default
check is combinational) rather than unreadable.

Usage: jedcompare_pof.py <bindir>
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HEADER = ('Name t; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\n'
          'Device %s;\n')
PINS = 'pin = [a, b, c, d, e]; pin = [y, z, w];\n'
LOGIC = 'y = a & b # !c & d; z = a $ b $ e; w = (a # d) & !e;\n'
CHANGED = 'y = a & b # !c & d; z = a $ b $ e; w = (a # d) & e;\n'
REGISTER = 'pin = clk; y.d = a & b; y.ck = clk; z = a $ b $ e; w = (a # d) & !e;\n'


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    for tool in ('cupl', 'max7fit', 'jedcompare', 'fit1502'):
        if not (bindir / (tool + suffix)).exists():
            print(f'SKIP: {tool} is not built')
            return 77
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    if not library.is_file():
        print('SKIP: device library is required')
        return 77
    env = dict(os.environ, LIBCUPL=str(library), FUSECRAFT_SHARE=str(library.parent))
    checks = 0
    with tempfile.TemporaryDirectory(prefix='jedcompare pof ') as temp:
        root = Path(temp)

        def run(tool, args, cwd=root, code=0):
            nonlocal checks
            p = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)], cwd=cwd, env=env,
                               capture_output=True, text=True, timeout=300)
            out = p.stdout + p.stderr
            assert p.returncode == code, (tool, args, p.returncode, out)
            checks += 1
            return out

        def fit(name, device, text):
            work = root / name
            work.mkdir()
            (work / 't.pld').write_text(HEADER % device + text)
            run('cupl', ['-jx', '-u', library, 't.pld'], work)
            return work

        def compare(left, right, code=0):
            return run('jedcompare', ['-u', library, left, right], code=code)

        epm = fit('epm', 'epm7032splcc44', PINS + LOGIC)
        pof = epm / 't.pof'
        assert pof.is_file(), list(epm.iterdir())
        # the ATF1502AS fit, with the pins max7fit chose
        report = (epm / 't.fit').read_text(errors='replace')
        pins = dict(re.findall(r'(?m)^([a-z])\s+(\d+)\s+(?:LC\d+|input)', report))
        assert sorted(pins) == ['a', 'b', 'c', 'd', 'e', 'w', 'y', 'z'], report
        locked = ''.join(f'pin {pins[n]} = {n}; ' for n in sorted(pins)) + '\n'
        jed = fit('atf', 'f1502plcc44', locked + LOGIC) / 't.jed'

        out = compare(pof, pof)
        assert 'no QF' not in out and out.count('epm7032splcc44, 5 used inputs, 3 outputs') == 2, out
        assert re.search(r'(?m)^Equivalent: \d+ input cubes of 5 inputs .*3 outputs', out), out
        for left, right in ((pof, jed), (jed, pof)):
            out = compare(left, right)
            assert re.search(r'(?m)^Equivalent: \d+ input cubes of 5 inputs', out), out
            assert 'f1502' in out.lower() or 'atf1502' in out.lower(), out

        # a changed design differs
        changed = fit('changed', 'f1502plcc44', locked + CHANGED) / 't.jed'
        out = compare(pof, changed, code=1)
        assert re.search(r'(?m)^Not equivalent: P%s is [01Z] versus [01Z]' % pins['w'], out), out

        # a register: inconclusive for the combinational check, not unreadable
        reg = fit('reg', 'epm7032splcc44', PINS + REGISTER) / 't.pof'
        out = compare(reg, reg, code=2)
        assert 'inconclusive' in out and out.rstrip().endswith(': storage') and 'no QF' not in out, out
        out = run('jedcompare', ['-u', library, '--sequential', reg, reg])
        assert out.rstrip().splitlines()[-1].startswith('Equivalent'), out
    print(f'jedcompare_pof: {checks} checks passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
