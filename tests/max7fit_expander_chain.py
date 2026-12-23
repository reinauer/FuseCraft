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

Where the cells of a LAB have no row 0 left for the expanders it reads
(FULL: 16 pins of LAB A with five terms each read x3), the expander
that reads others becomes a cell of another LAB, which holds x1 and x2;
max7fit used to give up.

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

FULL = '\n'.join(
    ['Name t; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;',
     'Device epm7032splcc44;', 'Property ALTERA { jtag = off; };',
     'pin 43 = a; pin 44 = b; pin 1 = c; pin 2 = d; pin 41 = e; pin 40 = f; pin 39 = g;',
     'pin 37 = h; pin 36 = i; pin 34 = j; pin 33 = k; pin 31 = l; pin 29 = m; pin 28 = n;'] +
    ['pin %d = o%d;' % (p, k) for k, p in enumerate([4, 5, 6, 7, 8, 9, 11, 12, 13, 14, 16, 17, 18, 19, 20, 21])] +
    ['pinnode = x1; pinnode = x2; pinnode = x3;',
     '!x1 = a & b & c;', '!x2 = d & e & !f;', '!x3 = x1 & x2 & g;',
     'o0 = x3 & h # !i & l & m & !n # !h & k & j & i # k & m & i & l # !m & !h & i & !n;',
     'o1 = x3 & i # m & k & n & !l # !j & !h & m & i # n & j & !k & !l # j & m & !h & n;',
     'o2 = x3 & j # l & !n & m & h # j & h & !m & k # !k & !i & !h & j # n & h & !k & !j;',
     'o3 = x3 & k # !h & j & n & l # j & l & !n & !i # i & !k & m & l # !h & l & !m & !j;',
     'o4 = x3 & l # !j & !l & n & !m # l & !n & !i & h # !l & !m & j & k # j & !m & !k & !n;',
     'o5 = x3 & m # j & !l & n & m # m & n & !i & !j # m & k & h & !l # n & !i & h & !j;',
     'o6 = x3 & n # !n & h & m & i # j & !m & h & n # !k & !j & n & !m # h & k & l & !m;',
     'o7 = x3 & h # k & m & l & j # !j & h & i & !m # !k & !l & h & !m # !h & l & !m & !k;',
     'o8 = x3 & i # !n & !l & k & h # i & !n & j & m # h & j & !i & !m # !n & !h & !m & !i;',
     'o9 = x3 & j # !m & !h & !l & k # !l & !j & !m & n # m & !n & !k & h # !l & k & h & !m;',
     'o10 = x3 & k # !m & k & n & !h # k & i & !n & m # n & j & h & k # l & !k & h & !j;',
     'o11 = x3 & l # i & n & k & !h # !n & !h & !j & m # !j & l & n & h # h & l & !n & !m;',
     'o12 = x3 & m # i & m & !n & !k # k & !j & !l & n # n & m & i & k # !k & !i & !n & m;',
     'o13 = x3 & n # !k & !l & i & !m # i & m & l & j # !j & i & !n & h # !i & j & k & !n;',
     'o14 = x3 & h # !l & m & n & !h # m & h & k & !i # i & !j & n & l # !h & !j & i & !n;',
     'o15 = x3 & i # !h & j & m & !n # !j & !n & k & l # !k & !i & l & !j # l & !j & !h & m;']) + '\n'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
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

        # LAB A has no row 0 left for x1, x2 and x3: x3 becomes a cell
        (work / 'full.pld').write_text(FULL)
        run('cupl', ['-jx', '-u', library, 'full.pld'], work)
        report = (work / 'full.fit').read_text(errors='replace')
        assert re.search(r'(?m)^x3\s+-\s+LC(1[7-9]|2\d|3[0-2]) ', report), report
        for x in ('x1', 'x2'):
            assert re.search(rf'(?m)^{x}\s+-\s+shared expander in LAB B$', report), (x, report)
        out = run('jedsim', ['-u', library, '--project', work / 'full', '--validate', 'full.pof'], work)
        assert out.startswith('PASS'), out
    print(f'{checks} checks passed')


if __name__ == '__main__':
    main()
