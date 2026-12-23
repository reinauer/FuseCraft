#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""max7fit places a buried node the design numbers in the cell of its number.

The CUPL node numbers of a MAX 7000 entry count on from its pins: node
pins + n is cell n (LAB A first). jedsim --project numbers the nodes of
a recovered project so, and max7fit puts each in the cell the original
fit had it in, with the cell settings fits of all three families have
shown (max7_attested_mode), as that fit may need them. Where the nodes
cannot all take their cells, max7fit warns and places them freely.

The cell that drives a global enable stays in the project, though it
only repeats another signal: max7fit makes such a cell where two pins
read one enable in both polarities, and a refit may need it to reach the
enable, as cells reach only some of them.

s, a D register on GCLK1 whose data is a sum of four terms through the
XOR input, takes setting 1202 (four sum rows, inverted XOR) in its own
cell when numbered, and 1212 (three rows) with a lender when not: the
settings max7fit was first checked with serve the free fit. jedsim
--project --validate reads each fit back into a project with the node
numbers and proves the refit equivalent.

A shared expander counts as the inputs of its term where the numbered
nodes do not fit otherwise, and any two of them (or one and another
literal) may be the XOR term, as an original fit reads them: s, numbered
for cell 6 with cell 5 taken, is a sum of four terms through the XOR
input whose XOR term is the product of the expanders x1 and x2. Mapped
as other designs are, s takes seven terms and would need cell 5 to lend
it; with the expanders as the XOR term it fits its own cell (1622), and
the nodes keep their numbers.

A numbered node may take a setting that fits of all three families have
shown in Quartus II and MAX+PLUS II probes of corpus settings: s, a
toggle register on a product clock with a product clear and preset
whose data is the complement of a sum of two terms, keeps cell 6 below
the numbered t with setting 033c (two rows, inverted). The settings
max7fit was first checked with hold one row with these controls, so
without 033c s needs t's cell to lend it a term.

Usage: max7fit_numbered.py <bindir>
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HEADER = 'Name t; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\nDevice %s;\n'
# pins of each entry: the node numbers start after them
ENTRIES = {'epm7032splcc44': (44, 4, 5, 6, 8, 9, 11, 12, 14, 43, 24),
           'epm7032aeplcc44': (44, 4, 5, 6, 8, 9, 11, 12, 14, 43, 24),
           'epm7064btqfp100': (100, 6, 8, 9, 10, 12, 13, 14, 16, 87, 40)}
BODY = """pin %d = a; pin %d = b; pin %d = c; pin %d = d; pin %d = e; pin %d = f; pin %d = g; pin %d = h;
pin %d = clk; pin %d = y;
pinnode %s = s;
pinnode %s = t;
s.d = (a & b # c & d # e & f # g & h) $ (a & h); s.ck = clk;
t = s & !b # c & d & e;
y = s & e # t & f;
"""

ENABLE = """pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = d;
pin 24 = y; pin 25 = z; pin 26 = w;
pinnode = e;
e = a & b # d;
y = c; y.oe = e;
z = !c; z.oe = !e;
w = c & a; w.oe = !e;
"""

EXPANDERS = """pin 4 = r1; pin 5 = b2; pin 6 = c; pin 8 = d; pin 9 = e; pin 11 = f;
pin 16 = i; pin 17 = j; pin 18 = k; pin 19 = l; pin 20 = p; pin 21 = q;
pin 27 = r2; pin 28 = r3; pin 29 = r4; pin 31 = r5; pin 33 = r6; pin 34 = r7;
pin 43 = clk; pin 24 = y; pin 25 = z; pin 26 = w;
pinnode 50 = s; pinnode 52 = u; pinnode 49 = v;
pinnode 54 = a; pinnode 55 = b; pinnode 56 = cc;
pinnode = x1; pinnode = x2;
a = r1 & !r2; b = r3 & b2; cc = r4 & !r5;
!x1 = p & !q;
!x2 = !p & q;
s = (a # b & cc # b & e & i & d # b & e & f & j & k) $ (x1 & x2);
u.d = c & r6; u.ck = clk;
v.d = b2 & r7; v.ck = clk;
y = s & l # u; z = v & s # a & r7; w = u $ v # b & cc;
"""

CONTROLS = """pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = d; pin 9 = e; pin 11 = f; pin 12 = g; pin 14 = h;
pin 24 = y; pin 25 = z;
pinnode 50 = s; pinnode 49 = t;
s.t = !(a & b & !s # c); s.ck = d & e; s.ar = f & g; s.ap = h & a;
t = s & b # c & h;
y = s & e; z = t & f;
"""


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='max7fit-numbered-') as temp:
        root = Path(temp)
        serial = 0

        def run(tool, args, cwd, code=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=cwd, env=env,
                               capture_output=True, text=True, timeout=600)
            out = p.stdout + p.stderr
            assert code is None or p.returncode == code, (tool, args, p.returncode, out[-3000:])
            checks += 1
            return out

        def fit(entry, s, t):
            nonlocal serial
            serial += 1
            work = root / f'fit{serial}'
            work.mkdir()
            pins = ENTRIES[entry][1:]
            (work / 't.pld').write_text(HEADER % entry + BODY % (*pins, s, t))
            out = run('cupl', ['-jx', '-u', library, 't.pld'], work)
            report = (work / 't.fit').read_text(errors='replace')
            cells = dict(re.findall(r'(?m)^([st])\s+-\s+LC(\d+)\s', report))
            modes = dict(re.findall(r'(?m)^([st])\s+-\s+LC\d+\s+([0-9a-f]{4})', report))
            lenders = int(re.search(r'(?m)^Logic cells\s+\d+/\d+ \((\d+) lending', report).group(1))
            return work, out, report, cells, modes, lenders

        def validate(work, label):
            dest = root / f'project {label}'
            out = run('jedsim', ['-u', library, '--project', dest, '--validate', work / 't.pof'], root)
            assert out.startswith('PASS'), (label, out)
            return (dest / 'recovered.pld').read_text()

        for entry, (base, *_) in ENTRIES.items():
            # numbered: s in cell 6, t in cell 17
            work, out, report, cells, modes, lenders = fit(entry, base + 6, base + 17)
            assert cells == {'s': '6', 't': '17'}, (entry, cells, report)
            assert modes['s'] == '1202' and lenders == 0, (entry, modes, report)
            assert re.search(r'(?m)^Later cell settings\s+1 ', report), report
            assert '1 cell takes a setting max7fit was not first checked with' in out, out
            text = validate(work, f'{entry} numbered')
            # the project numbers every node by its cell
            nodes = re.findall(r'(?m)^Pinnode (\d+) = LC(\d+);', text)
            assert nodes and all(int(n) == base + int(c) for n, c in nodes), (entry, text)
            assert (str(base + 6), '6') in nodes and (str(base + 17), '17') in nodes, (entry, nodes)
            assert not re.search(r'(?m)^Pinnode = ', text), text

            # free: the first settings, s with a lender
            work, out, report, cells, modes, lenders = fit(entry, '', '')
            assert modes['s'] == '1212' and lenders == 1, (entry, modes, report)
            assert 'Later cell settings' not in report and 'warning' not in out, (out, report)
            validate(work, f'{entry} free')

            # a number past the cells, and two nodes for one cell: placed
            # freely, with a warning
            for s, t, why in ((base + 6, 300, 't: node 300 is no cell of the EPM70'),
                              (base + 6, base + 6, f'node {base + 6} is the cell of s too')):
                work, out, report, cells, modes, lenders = fit(entry, s, t)
                assert why in out and 'they are placed freely' in out, (entry, out)
                assert modes['s'] == '1212' and lenders == 1, (entry, modes, report)
                validate(work, f'{entry} {t}')
        # e enables y and, inverted, z and w: max7fit repeats e in a cell
        # for the second polarity, which the project keeps and numbers
        work = root / 'enable'
        work.mkdir()
        (work / 't.pld').write_text(HEADER % 'epm7032splcc44' + ENABLE)
        run('cupl', ['-jx', '-u', library, 't.pld'], work)
        report = (work / 't.fit').read_text(errors='replace')
        cells = dict(re.findall(r'(?m)^(e|e\$oe)\s+-\s+LC(\d+)\s', report))
        assert set(cells) == {'e', 'e$oe'}, report
        text = validate(work, 'enable')
        e, copy = cells['e'], cells['e$oe']
        assert re.search(rf'(?m)^LC{copy} = LC{e};', text), (cells, text)
        assert re.search(rf'(?m)^Pinnode {44 + int(copy)} = LC{copy};', text), text
        assert len(re.findall(rf'(?m)^P\d+\.oe = !LC{copy};', text)) == 2, text
        # the expanders x1 and x2 as the XOR term of s, which keeps its cell
        work = root / 'expanders'
        work.mkdir()
        (work / 't.pld').write_text(HEADER % 'epm7032splcc44' + EXPANDERS)
        out = run('cupl', ['-jx', '-u', library, 't.pld'], work)
        report = (work / 't.fit').read_text(errors='replace')
        assert 'placed freely' not in out, out
        cells = dict(re.findall(r'(?m)^(s|u|v)\s+-\s+LC(\d+)\s', report))
        assert cells == {'s': '6', 'u': '8', 'v': '5'}, report
        assert re.search(r'(?m)^s\s+-\s+LC6\s+1622,', report), report
        assert re.search(r'(?m)^x1\s+-\s+shared expander', report), report
        validate(work, 'expanders')
        # s keeps its cell with the corpus setting 033c
        work = root / 'controls'
        work.mkdir()
        (work / 't.pld').write_text(HEADER % 'epm7032splcc44' + CONTROLS)
        out = run('cupl', ['-jx', '-u', library, 't.pld'], work)
        report = (work / 't.fit').read_text(errors='replace')
        assert 'placed freely' not in out, out
        assert '1 cell takes a setting max7fit was not first checked with' in out, out
        assert re.search(r'(?m)^s\s+-\s+LC6\s+033c\s*$', report), report
        assert re.search(r'(?m)^t\s+-\s+LC5\s', report), report
        validate(work, 'controls')
    print(f'{checks} checks passed')


if __name__ == '__main__':
    main()
