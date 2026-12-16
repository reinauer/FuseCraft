#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""max7fit fits a design that only its LAB-aware fallback places.

tests/max7fit/fit_fallback.pld fills an EPM7128SLC84 (121 of 128 cells):
50 outputs on given pins, 68 buried registers, shared expanders that the
pins of LAB A read, and three buried nodes that enable a quarter of the
outputs. The first placement leaves 26 signals without a PIA line and
the three enables without a global enable; the random search from it
ends with three signals still without a line. max7fit then starts again
from the first placement: it moves nodes to cells that a global enable
reaches and out of LABs that read more than 36 signals (pack_labs),
moves nodes within their LABs while that gives more signals a line
(route_cells), and searches within the LABs. Without those steps the
design does not fit (checked when the design was made; the fitter has
no switch to turn them off). The fit takes several minutes: the search
runs to its end before the fallback starts.

cupl -j fits the design; the fit report names the EPM7128SLC84 and every
output on its pin, and the POF is proven equivalent from power-up
(jedcompare --registers) to the ATF1508AS fit of the same design with
the pins max7fit chose.

Usage: max7fit_fallback.py <bindir>
"""
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
NAME = 'fit_fallback'


def run(bindir, args, cwd, code=0):
    p = subprocess.run([str(bindir / args[0]), *map(str, args[1:])], cwd=cwd,
                       capture_output=True, text=True, timeout=1500)
    out = p.stdout + p.stderr
    if code is not None:
        assert p.returncode == code, (args, p.returncode, out)
    return out


def report_pins(fit):
    pins = {}
    for line in fit.splitlines():
        m = re.match(r'(\S+)\s+(\d+)\s+(LC\d+|input)', line)
        if m:
            pins[m.group(1)] = int(m.group(2))
    return pins


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    bindir = Path(sys.argv[1]).resolve()
    for tool in ('cupl', 'max7fit', 'jedcompare', 'fit1508'):
        if not (bindir / tool).exists() and not (bindir / f'{tool}.exe').exists():
            print(f'SKIP: {tool} not built')
            return 77
    text = (ROOT / 'tests' / 'max7fit' / f'{NAME}.pld').read_text()
    work = Path(tempfile.mkdtemp(prefix='max7fit_fallback_'))
    try:
        mw, aw = work / 'epm7128s', work / 'atf1508'
        mw.mkdir()
        aw.mkdir()
        (mw / f'{NAME}.pld').write_text(text)
        out = run(bindir, ['cupl', '-jx', f'{NAME}.pld'], mw)
        assert 'EPM7128SLC84, 121/128 logic cells' in out, out
        fit = (mw / f'{NAME}.fit').read_text()
        pins = report_pins(fit)
        for m in re.finditer(r'(?m)^pin (\d+) = (o\d+);', text):
            assert pins.get(m.group(2)) == int(m.group(1)), (m.group(2), pins.get(m.group(2)))
        # the same design on the ATF1508AS, with the input pins max7fit chose
        locked = re.sub(r'(?m)^pin = (\w+);', lambda m: f'pin {pins[m.group(1)]} = {m.group(1)};', text)
        locked = re.sub(r'(?m)^Device \w+;', 'Device f1508plcc84;', locked)
        (aw / f'{NAME}.pld').write_text(locked)
        run(bindir, ['cupl', '-jx', f'{NAME}.pld'], aw)
        out = run(bindir, ['jedcompare', '--registers', mw / f'{NAME}.pof', aw / f'{NAME}.jed'], work)
        assert 'Equivalent from power-up' in out, out
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print('PASS: max7fit_fallback')
    return 0


if __name__ == '__main__':
    sys.exit(main())
