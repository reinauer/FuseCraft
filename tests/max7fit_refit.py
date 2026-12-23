#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""max7fit maps three things that refits of recovered MAX 7000 projects need.

The last pad takes a node, or the first. max7fit maps a design with a
node that several pads buffer (pa = n; pb = n) twice: once the first of
those pads takes the node's logic, once the last, and keeps the better
fit. A node the design numbers for a cell (pinnode 55 = n, cell 11 of an
EPM7032S) is taken only by the pad of that cell, here the first pad, pa
(pin 16, LC11). The last pad, pb (pin 41, LC17), cannot take it, so the
first one does. Before, the first pad left the node to the last one and
nobody took it: n kept its own cell, the cell of pa, and the fit with
the last pad failed ("n: node 55 is the cell of pa too"). That fit is
the one this design needs: m, a sum of nine terms that the pads pc (pin
14, LC10) and pd (pin 33, LC24) buffer, takes the terms of the cell
below its own, and below LC10 the numbered nodes k1 and k2 hold LC9 and
LC8. The first pad, pc, cannot get them; the last, pd, borrows from
LC23.

A numbered latch keeps its own cover. A node that holds its own value
(q = ... # q & e) gets a cover without glitches: q & X for each term X
of the rest, which here takes eight terms and the cell below. The node
numbered for LC4, with r and s numbered for LC3 and LC2, comes from a
fit in which LC4 held the node's own five terms; where the cover
without glitches takes more cells than the node's own cover, a numbered
node keeps its own one, and q, r and s keep their cells.

The XOR term may be the literals all terms share. y = c & !h, with c
four literals and h four terms of three, is a sum of many terms, but
the XOR of c and c & h: four terms and the XOR term, one cell of an
EPM7064S, as MAX+PLUS II fits it. The XOR term is now also the cube of
the literals that every term of the function, or of its complement,
has.

Each POF is proven equivalent (jedcompare --registers) to the ATF150x
fit of the same design on the same pins, the latches, which the ATF150x
model does not hold, to the max7fit fit without node numbers (whose
latches have covers without glitches).

Usage: max7fit_refit.py <bindir>
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HEADER = 'Name t; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\nDevice %s;\n'
PADS = """pin 43 = clk; pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = d; pin 9 = e; pin 11 = f; pin 12 = g;
pin 17 = h; pin 16 = pa; pin 41 = pb; pin 14 = pc; pin 33 = pd; pin 18 = y;
pinnode 55 = n;
pinnode 53 = k1; pinnode 52 = k2;
pinnode = m;
n.d = a & b # c; n.ck = clk;
pa = n; pb = n;
m = a & b & c # b & !c & d # c & d & !e # !a & e & f # a & !f & g # !b & g & h # d & !g & !h
  # e & h & !a # f & !d & c;
pc = m; pd = m;
k1.d = a & h; k1.ck = clk; k2.d = b & g; k2.ck = clk;
y = k1 $ k2;
"""
LATCH = """pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = d; pin 9 = e; pin 11 = f; pin 12 = g;
pin 24 = y; pin 25 = z; pin 26 = w;
pinnode 48 = q; pinnode 47 = r; pinnode 46 = s;
q = !a & b & c & d & !e # a & !b & !d & !e # a & !b & !c & !e # b & !c & f & !e # q & e;
r = a & f # r & g; s = b & g # s & f;
y = q & g; z = r & c; w = s & d;
"""
COMMON = """pin 6 = a; pin 8 = b; pin 9 = c; pin 10 = d; pin 12 = e; pin 13 = f; pin 14 = g; pin 16 = h;
pin 17 = i; pin 19 = j; pin 20 = k; pin 21 = l; pin 23 = m; pin 87 = n;
pin 40 = y;
y = a & b & !c & d & !(!e & f & !g # !h & i & !j # !k & l & !m # !e & !g & !n);
"""


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    for tool in ('cupl', 'max7fit', 'jedcompare', 'fit1502', 'fit1504'):
        if not (bindir / (tool + suffix)).exists():
            print(f'SKIP: {tool} is not built')
            return 77
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='max7fit-refit-') as temp:
        root = Path(temp)

        def run(tool, args, cwd, code=0):
            nonlocal checks
            p = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)], cwd=cwd, env=env,
                               capture_output=True, text=True, timeout=600)
            out = p.stdout + p.stderr
            assert p.returncode == code, (tool, args, p.returncode, out[-3000:])
            checks += 1
            return out

        def fit(name, epm, atf, body):
            """the EPM fit (its cupl output and report) and its proof
            against the fit of the same design without node numbers: for
            the ATF150x (atf), or, where the ATF150x model holds no
            combinational loop, for the same part"""
            work, alt = root / name, root / (name + '-free')
            work.mkdir()
            alt.mkdir()
            (work / 't.pld').write_text(HEADER % epm + body)
            out = run('cupl', ['-jx', '-u', library, 't.pld'], work)
            report = (work / 't.fit').read_text(errors='replace')
            (alt / 't.pld').write_text(HEADER % (atf or epm) + re.sub(r'pinnode \d+ =', 'pinnode =', body))
            run('cupl', ['-jx', '-u', library, 't.pld'], alt)
            other = alt / ('t.jed' if atf else 't.pof')
            proof = run('jedcompare', ['-u', library, '--registers', work / 't.pof', other], root)
            assert 'Equivalent from power-up' in proof, (name, proof)
            cells = dict(re.findall(r'(?m)^(\w+)\s+(?:\d+|-)\s+LC(\d+)\b', report))
            return out, report, cells

        # the first pad takes the numbered node that the last cannot
        out, report, cells = fit('pads', 'epm7032splcc44', 'f1502plcc44', PADS)
        assert 'placed freely' not in out, out
        assert cells.get('k1') == '9' and cells.get('k2') == '8', (cells, report)
        assert cells.get('pa') == '11' and 'n' not in cells, (cells, report)
        # pd takes m with the terms of LC23; pc only buffers it
        assert re.search(r'(?m)^pd\s+33\s+LC24\s+\w+, terms of LC23', report), report
        assert not re.search(r'(?m)^pc\s+.*terms of', report), report

        # a numbered latch keeps its own cover, and its cell
        out, report, cells = fit('latch', 'epm7032splcc44', None, LATCH)
        assert 'placed freely' not in out, out
        assert (cells.get('q'), cells.get('r'), cells.get('s')) == ('4', '3', '2'), (cells, report)
        assert not re.search(r'(?m)^q\s+.*terms of', report), report

        # the XOR term of the shared literals: one cell, five terms
        out, report, cells = fit('common', 'epm7064stqfp100', 'f1504tqfp100', COMMON)
        assert re.search(r'(?m)^Logic: 1 macrocells, 0 registers, 5 product terms', report), report
        assert not re.search(r'(?m)^y\s+.*terms of', report), report
    print(f'max7fit_refit: {checks} checks passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
