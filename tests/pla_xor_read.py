#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The fitters read the XOR form of the PLA (doc/pla-xor.md).

tests/pla_xor/xr.pld has outputs whose equations are XORs: a combinational
output, an active-low one, a D register on an active-low pin, a T register
and a buried node that another output reads.  For the ATF1504 (fit1504) and
the XC95144XL (xc95fit) the directory holds the PLA of the design in the
XOR form (xr_<device>_xor.<ext>, the outputs y.X1, y.X2, ...) and with
every XOR multiplied out (xr_<device>_flat.<ext>).  Each fitter fits both,
and jedsim steps the two fuse maps through the same random sequences of
input levels: every output must agree, the pins matched by name, since the
two fits may place them differently.

Usage: pla_xor_read.py <bindir>
"""
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent / 'pla_xor'
EXE = '.exe' if os.name == 'nt' else ''
LINE = re.compile(r'^#\d+\s+in:(.*?)\|\s*out:(.*)$')
# fixture, fitter, its arguments after the input file
CASES = [
    ('xr_f1504', 'tt2', 'fit1504', ['-CUPL', '-dev', 'P1504C84', '-JTAG', 'OFF']),
    ('xr_xc95144xl', 'pla', 'xc95fit', ['-p', 'xc95144xl-tq100']),
]


def pins_of(work):
    """{signal: 'P<n>'} from the .pin file (fit150x) or the fit report (xc95fit)"""
    pins = {}
    pin = work / 'xr.pin'
    if pin.exists():
        for m in re.finditer(r'^(\w+)\s*:\s*(\d+)\s*$', pin.read_text(errors='replace'), re.M):
            if int(m.group(2)) < 600:
                pins[m.group(1)] = 'P' + m.group(2)
    fit = work / 'xr.fit'
    if not pins and fit.exists():
        for m in re.finditer(r'^\s+(P\d+)\s+\S+\s+\S+\s+(\S+)$', fit.read_text(errors='replace'), re.M):
            pins[m.group(2)] = m.group(1)
    return pins


def simulate(bindir, work, pins, vectors):
    """output levels by signal name after power-up and after each vector"""
    cmds = ['step']
    for v in vectors:
        levels = ' '.join('%s=%d' % (pins[k], b) for k, b in v.items() if k in pins)
        if levels:
            cmds.append('set ' + levels)
        cmds.append('step')
    p = subprocess.run([str(Path(bindir) / ('jedsim' + EXE)), str(work / 'xr.jed')],
                       input='\n'.join(cmds) + '\n', capture_output=True, text=True, timeout=120)
    by_pin = {p: n for n, p in pins.items()}
    rows = []
    for line in p.stdout.splitlines():
        m = LINE.match(line)
        if m:
            outs = dict(w.split('=') for w in m.group(2).split())
            rows.append({by_pin[k]: x for k, x in outs.items() if k in by_pin})
    assert len(rows) == len(vectors) + 1, (work, p.stderr)
    return rows


def main():
    bindir = Path(sys.argv[1]).resolve()
    failures = 0
    for fixture, ext, fitter, args in CASES:
        results = {}
        tmp = Path(tempfile.mkdtemp(prefix='plaxor_'))
        try:
            for form in ('flat', 'xor'):
                work = tmp / form
                work.mkdir()
                shutil.copy(ROOT / ('%s_%s.%s' % (fixture, form, ext)), work / ('xr.' + ext))
                cmd = [str(bindir / (fitter + EXE))]
                cmd += ['-i', 'xr.' + ext] + args if fitter != 'xc95fit' else ['xr.' + ext] + args
                p = subprocess.run(cmd, cwd=work, capture_output=True, text=True, timeout=120)
                assert p.returncode == 0 and (work / 'xr.jed').exists(), (fixture, form, p.stdout + p.stderr)
                results[form] = (work, pins_of(work))
            outputs = ['y', 'z', 'q', 't', 'w']
            for form, (work, pins) in results.items():
                missing = [o for o in outputs + ['a', 'b', 'c', 'd', 'e', 'clk'] if o not in pins]
                assert not missing, (fixture, form, 'no pin for', missing)
                assert 'n' not in pins, (fixture, form, 'the node n has a pin')
            rng = random.Random(1)
            for seq in range(8):
                vectors = [{k: rng.randint(0, 1) for k in ('a', 'b', 'c', 'd', 'e', 'clk')} for _ in range(48)]
                ra = simulate(bindir, *results['flat'], vectors)
                rb = simulate(bindir, *results['xor'], vectors)
                for i, (x, y) in enumerate(zip(ra, rb)):
                    bad = [o for o in outputs if x.get(o) != y.get(o)]
                    if bad:
                        failures += 1
                        print('FAIL %s: %s differ at step %d of sequence %d: %s / %s'
                              % (fixture, bad, i, seq, x, y))
                        break
                else:
                    continue
                break
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
    print('PASS' if not failures else 'FAIL', '%d fixtures' % len(CASES))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
