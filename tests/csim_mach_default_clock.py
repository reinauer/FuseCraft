#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Registers of the MACH 1xx and 2xx entries clocked by the default clock pin.

A register whose design gives it no .ckmux (or .ck) is clocked by the
device's default clock pin, at its rising edge; the fitter announces that
pin (z5121). For every MACH 1xx and 2xx entry a D and a T register without
a clock equation are simulated from the equations with the clock signal
declared on that pin, against a model written here; on one entry the
clock pin is declared active low, so that the register loads when the
signal falls. Where machfitr was built, the pin the fitter names must be
the one the simulation clocks from.

Before, the simulation found no clock for such a register, which then
never changed.

Usage: csim_mach_default_clock.py <bindir>
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
suffix = '.exe' if os.name == 'nt' else ''
library = bindir.parent / 'share/fusecraft/fusecraft.dl'
env = dict(os.environ, LIBCUPL=str(library))
for key in ('FUSECRAFT_SHARE', 'FUSECRAFT_FITTERS', 'FITTERDIR', 'FUSECRAFT_PLA_XOR'):
    env.pop(key, None)

HEADER = ('Name t; PartNo 1; Date 1/1/26; Revision 1; Designer x; Company x;\n'
          'Assembly x; Location x; Device {device};\n')
BODY = '''PIN {0} = {5}clk; PIN {1} = d; PIN {2} = en;
PIN {3} = q; PIN {4} = t;
q.d = d;
t.t = en;
'''
# device: default clock pin, then pins d, en, q, t
DEVICES = {
    'mach110': [35, 2, 3, 4, 5], 'mach111': [35, 2, 3, 4, 5], 'mach120': [50, 2, 3, 4, 5],
    'mach130': [65, 3, 4, 5, 6], 'mach131': [65, 3, 4, 5, 6], 'mach210': [35, 2, 3, 4, 5],
    'mach211': [35, 2, 3, 4, 5], 'mach215': [13, 2, 3, 4, 5], 'mach220': [50, 2, 3, 4, 5],
    'mach221': [50, 2, 3, 4, 5], 'mach231': [65, 3, 4, 5, 6],
}
# clk d en, as signal values
STIMULUS = ['0 0 0', 'C 1 1', 'C 0 1', '0 1 0', '1 1 1', '0 0 1', 'C 1 0', '1 1 1', '0 0 0']


def model(active_low):
    q = t = 0
    clk = 0
    rows = []
    for line in STIMULUS:
        c, d, en = line.split()
        d, en = int(d), int(en)
        level = 0 if c == 'C' else int(c)
        # rising edges of the pin: within a C pulse (0-1-0) once, at its
        # start for an active-high pin and at its end for an active-low one
        edge = c == 'C' or (level != clk and level == (0 if active_low else 1))
        if edge:
            q = d
            t ^= en
        clk = level
        rows.append('%s  %s%s' % (line, 'LH'[q], 'LH'[t]))
    return rows


def run(tool, args, cwd):
    return subprocess.run([str(bindir / (tool + suffix)), *args], cwd=cwd, env=env,
                          capture_output=True, text=True, timeout=300)


fitter = (bindir / ('machfitr' + suffix)).is_file()
checks = 0
with tempfile.TemporaryDirectory(prefix='csim_mach_default_clock ') as tmp:
    for device, pins in DEVICES.items():
        for active_low in ((False, True) if device == 'mach210' else (False,)):
            work = Path(tmp) / ('%s%s' % (device, '-low' if active_low else ''))
            work.mkdir()
            (work / 't.pld').write_text(HEADER.format(device=device) +
                                        BODY.format(*pins, '!' if active_low else ''))
            p = run('cupl', ['-jax' if fitter else '-ax', 't.pld'], work)
            assert p.returncode == 0, (device, p.stdout + p.stderr)
            if fitter:
                named = re.search(r'z5121: .* Pin (\d+)', p.stdout + p.stderr)
                assert named and int(named.group(1)) == pins[0], (device, p.stdout + p.stderr)
                checks += 1
            (work / 't.si').write_text(HEADER.format(device=device) +
                                       'ORDER: clk, d, en, %%2, q, t;\nVECTORS:\n%s\n' %
                                       '\n'.join(model(active_low)))
            p = run('csim', ['-l', 't'], work)
            assert p.returncode == 0, (device, active_low, p.stdout + (work / 't.so').read_text())
            checks += 1

print('csim_mach_default_clock: %d checks passed%s' % (
    checks, '' if fitter else ' (machfitr was not built)'))
