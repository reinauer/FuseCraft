#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""cupl -j fits designs for the EPM7160S entries with max7fit.

epm7160splcc84, epm7160stqfp100 and epm7160spqfp160 name the part and
the package as the MAX 7000 reader does. The two designs of tests/xc95fit
used by max7fit_aeb (a T flip-flop counter with enable and reset;
preset, both clock edges, a reset pin and output enables in both
polarities) are compiled for each entry with cupl -j, and the POF names
the EPM7160S package.

The PLCC 84 and TQFP 100 fits are proven equivalent from power-up, with
jedcompare --registers, to the same design fitted for the ATF1508AS in
the same package on the pins max7fit chose: every I/O pin of these two
entries is an I/O pin of the ATF1508AS. Read as the PQFP 160 (the POF's
order code replaced; the programming data is the die's, and the PQFP 160
bonds every pad), each of them is proven equivalent to the design
fitted for the PQFP 160 entry with its pins moved to the pins of the
same cells. A design that drives every I/O pin of an entry from the four
dedicated inputs fits, and gives the pins and cells. A register on a pin
declared active low warns that it powers up at 1, as on the other S
parts.

Usage: max7fit_epm7160s.py <bindir>
"""
import re
import sys
import tempfile
from pathlib import Path

import max7fit_aeb as aeb

ROOT = Path(__file__).resolve().parents[1]
# entry, ATF1508AS entry of the same package
ENTRIES = [('epm7160splcc84', 'f1508plcc84'), ('epm7160stqfp100', 'f1508tqfp100')]
# entry, entry of the die that bonds every cell of the first, its order code
PACKAGES = [('epm7160splcc84', 'epm7160spqfp160', 'EPM7160SQC160'),
            ('epm7160stqfp100', 'epm7160spqfp160', 'EPM7160SQC160')]
# I/O pins and dedicated inputs of each entry
COUNTS = {'epm7160splcc84': 60, 'epm7160stqfp100': 80, 'epm7160spqfp160': 100}

checks = 0


def prove(bindir, work, name, text, epm, atf):
    """the fit for epm equals the ATF1508AS fit with the same pins"""
    global checks
    mw, aw = work / f'{name}-{epm}', work / f'{name}-{epm}-{atf}'
    mw.mkdir()
    aw.mkdir()
    (mw / f'{name}.pld').write_text(aeb.device(text, epm))
    aeb.run(bindir, ['cupl', '-jx', f'{name}.pld'], mw)
    fit = (mw / f'{name}.fit').read_text()
    pof = mw / f'{name}.pof'
    assert pof.exists(), fit
    package = {'plcc84': 'LC84', 'tqfp100': 'TC100', 'pqfp160': 'QC160'}[epm[8:]]
    assert aeb.pof_part(pof) == f'EPM7160S{package}', (epm, aeb.pof_part(pof))
    (aw / f'{name}.pld').write_text(aeb.device(aeb.lock(text, aeb.report_pins(fit)), atf))
    aeb.run(bindir, ['cupl', '-jx', f'{name}.pld'], aw)
    out = aeb.run(bindir, ['jedcompare', '--registers', pof, aw / f'{name}.jed'], work)
    assert 'Equivalent from power-up' in out, (name, epm, out)
    checks += 1


def main():
    global checks
    bindir = Path(sys.argv[1]).resolve()
    for tool in ('cupl', 'max7fit', 'jedcompare', 'jedsim', 'fit1508'):
        if not (bindir / tool).exists() and not (bindir / (tool + '.exe')).exists():
            print(f'SKIP: {tool} is not built')
            return 77
    with tempfile.TemporaryDirectory(prefix='max7fit-7160s-') as temp:
        work = Path(temp)
        cells = {}
        for epm, count in COUNTS.items():
            roles = aeb.portmap(epm)
            assert sum(r == 'io' for r in roles.values()) == count, epm
            cells[epm] = aeb.every_pin(bindir, work, epm)
            # every cell of the PQFP 160 has its pad
            if epm == 'epm7160spqfp160':
                assert sorted(cells[epm].values()) == sorted(
                    c for c in range(1, 161) if (0xb5b5 >> ((c - 1) % 16)) & 1), cells[epm]
        for name in aeb.DESIGNS:
            text = (ROOT / 'tests/xc95fit' / f'{name}.pld').read_text()
            for epm, atf in ENTRIES:
                prove(bindir, work, name, text, epm, atf)
            for epm, twin, order in PACKAGES:
                aeb.moved(bindir, work, name, text, epm, twin, order, cells)
        # a register on an active-low pin: the S part warns
        w = work / 'low'
        w.mkdir()
        (w / 'low.pld').write_text('Name low; Device epm7160stqfp100;\npin 87 = clk; pin 1 = a;\n'
                                   'pin 2 = !q;\nq.d = a;\nq.ck = clk;\n')
        out = aeb.run(bindir, ['cupl', '-jx', 'low.pld'], w)
        assert 'powers up at 1' in out, out
        checks += 1
    print(f'PASS: {len(COUNTS)} EPM7160S entries, {checks + aeb.checks} checks')
    return 0


if __name__ == '__main__':
    sys.exit(main())
