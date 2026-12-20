#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""max7fit lets a shared expander read other shared expanders of its LAB.

The logic array of a MAX 7000 LAB gives every product term the 36 PIA
lines and the 16 shared expander outputs of the LAB, the terms that are
themselves shared expanders too. Quartus II fits use that: a recovered
project (jedsim --project) can hold an expander whose term reads the
output of another, such as !x3 = x1 & x2 & g. max7fit used to make such
an expander a cell of its own, which reads x1 and x2 through the PIA,
and its readers read x3 through the PIA as well. A full LAB then has no
cell or PIA line left, and the refit fails where the original fit did
not.

Here 30 buried registers, y and z take all 32 cells of an EPM7032S. x3
reads the expanders x1 and x2: as an expander it fits; as a cell it
would be the 33rd. jedsim reads the chain back (EXPn reading EXPm), and
jedsim --project --validate proves the refit of the recovered project,
which writes the chain again, equivalent.

A cell may also read an expander's term rather than its output (z reads
!x3 below, the term x1 & x2 & g): max7fit then writes the term's
literals into the cell's term, and the outputs of x1 and x2 stay
expanders. It used to take x3's output there, the complement, and its
read-back check refused the POF.

Usage: max7fit_expander_chain.py <bindir>
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

N = 30
DESIGN = '\n'.join(
    ['Name t; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;',
     'Device epm7032splcc44;',
     'pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = d; pin 9 = e; pin 11 = f; pin 12 = g; pin 14 = h;',
     'pin 43 = clk; pin 24 = y; pin 25 = z;',
     'pinnode = x1; pinnode = x2; pinnode = x3;'] +
    ['pinnode = n%d;' % k for k in range(1, N + 1)] +
    ['!x1 = a & b & c;', '!x2 = d & e & !f;', '!x3 = x1 & x2 & g;', 'n1.d = h; n1.ck = clk;'] +
    ['n%d.d = n%d; n%d.ck = clk;' % (k, k - 1, k) for k in range(2, N + 1)] +
    ['y.d = x3 & n%d; y.ck = clk;' % N, 'z = x3 & !h # x1 & x2;']) + '\n'

TERM = '\n'.join(
    ['Name t; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;',
     'Device epm7032splcc44;',
     'pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = d; pin 9 = e; pin 11 = f; pin 12 = g; pin 14 = h;',
     'pin 16 = i; pin 17 = j; pin 24 = y; pin 25 = z; pin 26 = w;',
     'pinnode = x1; pinnode = x2; pinnode = x3;',
     '!x1 = a & b & c;', '!x2 = d & e & !f;', '!x3 = x1 & x2 & g;',
     'y = x3 & h # x3 & i # x3 & j;', 'z = !x3 & h # !x3 & i & j;', 'w = x3 & !h & !i;']) + '\n'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/lincupl/lincupl.dl'
    env = dict(os.environ, LINCUPL_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0

    def run(tool, args, cwd):
        nonlocal checks
        exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
        p = subprocess.run([str(exe), *map(str, args)], cwd=cwd, env=env,
                           capture_output=True, text=True, timeout=600)
        out = p.stdout + p.stderr
        assert p.returncode == 0, (tool, args, p.returncode, out[-3000:])
        checks += 1
        return out

    with tempfile.TemporaryDirectory(prefix='max7fit-chain-') as temp:
        work = Path(temp)
        (work / 't.pld').write_text(DESIGN)
        run('cupl', ['-jx', '-u', library, 't.pld'], work)
        report = (work / 't.fit').read_text(errors='replace')
        assert re.search(r'(?m)^Logic cells\s+32/32 ', report), report
        for x in ('x1', 'x2', 'x3'):
            assert re.search(rf'(?m)^{x}\s+-\s+shared expander in LAB ', report), (x, report)
        # the read-back: one expander reads two others
        eq = run('jedsim', ['-u', library, '--equations', 't.pof'], work)
        chained = re.findall(r'(?m)^!EXP\d+\s+=>\n\s+EXP\d+ & EXP\d+ & P12$', eq)
        assert len(chained) == 1, eq
        # the recovered project writes the chain again, and its refit is
        # equivalent
        out = run('jedsim', ['-u', library, '--project', work / 'project', '--validate', 't.pof'], work)
        assert out.startswith('PASS'), out
        text = (work / 'project' / 'recovered.pld').read_text()
        assert re.search(r'(?m)^!EXP\d+ = EXP\d+ & EXP\d+ & P12;', text), text
        refit = (work / 'project' / 'recovered.fit').read_text(errors='replace')
        assert len(re.findall(r'(?m)^EXP\d+\s+-\s+shared expander in LAB ', refit)) == 3, refit

        # a cell reads the term of the chained expander
        (work / 'term.pld').write_text(TERM)
        run('cupl', ['-jx', '-u', library, 'term.pld'], work)
        report = (work / 'term.fit').read_text(errors='replace')
        for x in ('x1', 'x2', 'x3'):
            assert re.search(rf'(?m)^{x}\s+-\s+shared expander in LAB ', report), (x, report)
        eq = run('jedsim', ['-u', library, '--equations', 'term.pof'], work)
        assert re.search(r'(?m)^\s+EXP\d+ & EXP\d+ & P12 & P14$', eq), eq
        out = run('jedsim', ['-u', library, '--project', work / 'term', '--validate', 'term.pof'], work)
        assert out.startswith('PASS'), out
    print(f'{checks} checks passed')


if __name__ == '__main__':
    main()
