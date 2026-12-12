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

tests/pla_xor/tg.pld is a design whose XOR form for the ATF1504 has a
buried node, itself the XOR of others, read by several XOR operands, while
the fitter implements one of the node's own operands complemented: every
reference to that operand must be inverted once, also where the node is
substituted into more than one function (tg_f1504_{flat,xor}.tt2).

tests/pla_xor/gx.pld is a design whose XOR form for the ATF1504 uses the
XOR gates of the macrocells for a wide XOR, and whose minimisation folds
those functions into their readers and gives new functions their ids: the
fitter must not take such a function for an XOR of the list, nor stop
with an internal error (gx_f1504_{flat,xor}.tt2).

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
F1504 = ['-CUPL', '-dev', 'P1504C84', '-JTAG', 'OFF']
XR = (['a', 'b', 'c', 'd', 'e', 'clk'], ['y', 'z', 'q', 't', 'w'])
TG = (['i0', 'i1', 'i2', 'i3', 'i4', 'i5', 'clk'], ['o0', 'o1', 'o2', 'o3'])
GX = (['i0', 'i1', 'i2', 'i3', 'i4', 'i5', 'i6', 'i7'], ['o0', 'o1', 'o2'])
# fixture, design, fitter, its arguments after the input file, (inputs, outputs)
CASES = [
    ('xr_f1504', 'xr', 'tt2', 'fit1504', F1504, XR),
    ('xr_xc95144xl', 'xr', 'pla', 'xc95fit', ['-p', 'xc95144xl-tq100'], XR),
    ('tg_f1504', 'tg', 'tt2', 'fit1504', F1504, TG),
    ('gx_f1504', 'gx', 'tt2', 'fit1504', F1504, GX),
]


def pins_of(work, design):
    """{signal: 'P<n>'} from the .pin file (fit150x) or the fit report (xc95fit)"""
    pins = {}
    pin = work / (design + '.pin')
    if pin.exists():
        for m in re.finditer(r'^(\w+)\s*:\s*(\d+)\s*$', pin.read_text(errors='replace'), re.M):
            if int(m.group(2)) < 600:
                pins[m.group(1)] = 'P' + m.group(2)
    fit = work / (design + '.fit')
    if not pins and fit.exists():
        for m in re.finditer(r'^\s+(P\d+)\s+\S+\s+\S+\s+(\S+)$', fit.read_text(errors='replace'), re.M):
            pins[m.group(2)] = m.group(1)
    return pins


def simulate(bindir, work, design, pins, vectors):
    """output levels by signal name after power-up and after each vector"""
    cmds = ['step']
    for v in vectors:
        levels = ' '.join('%s=%d' % (pins[k], b) for k, b in v.items() if k in pins)
        if levels:
            cmds.append('set ' + levels)
        cmds.append('step')
    p = subprocess.run([str(Path(bindir) / ('jedsim' + EXE)), str(work / (design + '.jed'))],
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
    for fixture, design, ext, fitter, args, (inputs, outputs) in CASES:
        results = {}
        tmp = Path(tempfile.mkdtemp(prefix='plaxor_'))
        try:
            for form in ('flat', 'xor'):
                work = tmp / form
                work.mkdir()
                source = design + '.' + ext
                shutil.copy(ROOT / ('%s_%s.%s' % (fixture, form, ext)), work / source)
                cmd = [str(bindir / (fitter + EXE))]
                cmd += ['-i', source] + args if fitter != 'xc95fit' else [source] + args
                p = subprocess.run(cmd, cwd=work, capture_output=True, text=True, timeout=120)
                assert p.returncode == 0 and (work / (design + '.jed')).exists(), (fixture, form, p.stdout + p.stderr)
                # a fit that stops with an internal error and succeeds only
                # in a second run (without the XOR gates) is a failure too
                assert 'internal error' not in p.stdout + p.stderr, (fixture, form, p.stdout + p.stderr)
                results[form] = (work, design, pins_of(work, design))
            for form, (work, _, pins) in results.items():
                missing = [o for o in outputs + inputs if o not in pins]
                assert not missing, (fixture, form, 'no pin for', missing)
                assert 'n' not in pins, (fixture, form, 'the node n has a pin')
            rng = random.Random(1)
            for seq in range(8):
                vectors = [{k: rng.randint(0, 1) for k in inputs} for _ in range(48)]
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
