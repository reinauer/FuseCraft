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


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/lincupl/lincupl.dl'
    env = dict(os.environ, LINCUPL_SHARE=str(library.parent))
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
    print(f'{checks} checks passed')


if __name__ == '__main__':
    main()
