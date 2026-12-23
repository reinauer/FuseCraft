#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The power-up level of latches from the equations and from the fitted map.

The XC9500 and XC9500XL macrocells have no latch: the fitter builds one
from logic that holds its value through its own feedback, and such a loop
has no defined level at power-up. Their latches therefore start unknown
until .le opens them or a reset sets them. The ispMACH 4000 and ATF1504
macrocells have latches of their own, which power up low. One design with
latches on an active-high and an active-low pin and on a buried node, one
of them with a reset, is simulated with a model written here: csim checks
the vectors against the equations of the design and, as pin levels on the
pin numbers, against the fuse map the fitter wrote (csim -f).

Before, the equations of the XC9500 and XC9500XL entries started every
latch low, while the fuse map started it unknown.

Usage: csim_latch_powerup.py <bindir>
"""
import os
from pathlib import Path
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
INPUTS = ['d', 'le', 'rst']
OUTPUTS = ['l', 'm', 'w']
LOW = {'m'}
BODY = '''PIN {0} = d; PIN {1} = le; PIN {2} = rst;
PIN {3} = l; PIN {4} = !m; PIN {5} = w;
NODE k;
l.l = d; l.le = le;
m.l = d; m.le = le; m.ar = rst;
k.l = d; k.le = le;
w = k;
'''
# device: pins d, le, rst, l, m, w; fitter; whether the latches start unknown
DEVICES = {
    'xc9536pc44': ([1, 2, 3, 11, 12, 13], 'xc95fit', True),
    'xc9572xlvq44': ([2, 3, 5, 6, 7, 8], 'xc95fit', True),
    'lc4032v-tq44': ([3, 4, 7, 8, 9, 13], 'machfitr', False),
    'f1504plcc44': ([5, 6, 8, 16, 17, 18], 'fit1504', False),
}
# d le rst
STIMULUS = ['0 0 0', '1 0 0', '0 0 1', '0 0 0', '1 1 0', '0 0 0', '0 1 0', '1 0 1']


def model(unknown):
    start = None if unknown else 0
    state = {'l': start, 'm': start, 'k': start}
    rows = []
    for line in STIMULUS:
        d, le, rst = (int(v) for v in line.split())
        if le:
            state['l'] = state['k'] = d
            state['m'] = 0 if rst else d
        elif rst:
            state['m'] = 0
        rows.append((line, {'l': state['l'], 'm': state['m'], 'w': state['k']}))
    return rows


def level(value, invert=False):
    return 'X' if value is None else 'LH'[value ^ invert]


def run(tool, args, cwd):
    return subprocess.run([str(bindir / (tool + suffix)), *args], cwd=cwd, env=env,
                          capture_output=True, text=True, timeout=300)


checks = skipped = 0
with tempfile.TemporaryDirectory(prefix='csim_latch_powerup ') as tmp:
    for device, (pins, fitter, unknown) in DEVICES.items():
        if not (bindir / (fitter + suffix)).is_file():
            print('%s was not built: %s skipped' % (fitter, device))
            skipped += 1
            continue
        work = Path(tmp) / device
        work.mkdir()
        (work / 't.pld').write_text(HEADER.format(device=device) + BODY.format(*pins))
        p = run('cupl', ['-jax', 't.pld'], work)
        assert p.returncode == 0, (device, p.stdout + p.stderr)
        rows = model(unknown)

        vectors = ''.join('%s  %s\n' % (given, ''.join(level(values[name]) for name in OUTPUTS))
                          for given, values in rows)
        (work / 't.si').write_text(HEADER.format(device=device) + 'ORDER: %s, %%2, %s;\nVECTORS:\n%s' % (
            ', '.join(INPUTS), ', '.join(OUTPUTS), vectors))
        p = run('csim', ['-l', 't'], work)
        assert p.returncode == 0, (device, p.stdout + (work / 't.so').read_text())
        checks += 1

        # The fuse map, stepped with pin levels on the pin numbers
        mapped = work / 'map'
        mapped.mkdir()
        (mapped / 't.jed').write_bytes((work / 't.jed').read_bytes())
        levels = ''.join('%s  %s\n' % (given, ''.join(level(values[name], name in LOW)
                                                       for name in OUTPUTS))
                         for given, values in rows)
        (mapped / 't.si').write_text('ORDER: %s, %%2, %s;\nVECTORS:\n%s' % (
            ', '.join('P%d' % pin for pin in pins[:3]), ', '.join('P%d' % pin for pin in pins[3:]),
            levels))
        p = run('csim', ['-fl', 't'], mapped)
        assert p.returncode == 0, (device, p.stdout + (mapped / 't.so').read_text())
        checks += 1

if checks == 0:
    sys.exit(77)
print('csim_latch_powerup: %d checks passed, %d devices skipped' % (checks, skipped))
