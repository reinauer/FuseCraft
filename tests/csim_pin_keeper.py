#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The pin keeper of the ATF1502, ATF1504 and ATF1508 in the simulation of
the equations and of the fitted map.

A combinational and a registered output have an output enable from a pin,
and two more outputs read their pins back with .io. While an output is
disabled and the test vector does not drive its pin, the pin keeper holds
the last level the pin had, driven by the output or by the vector; before
the pin had a level, it reads unknown. The fitter switches the keeper on
unless the design says PROPERTY ATMEL { pin_keep = off }; then the
undriven pin reads unknown. A model written here gives the values. csim
checks the vectors against the equations of the design and, as pin levels
on the pin numbers, against the fuse map the fitter wrote (csim -f).

Before, the equations read an undriven pin as unknown with the keeper on
as well, while the fuse map held its level.

Usage: csim_pin_keeper.py <bindir>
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
for key in ('FUSECRAFT_SHARE', 'FUSECRAFT_FITTERS', 'FITTERDIR', 'FUSECRAFT_PLA_XOR',
            'FUSECRAFT_FIT150X_MODE'):
    env.pop(key, None)

HEADER = ('Name t; PartNo 1; Date 1/1/26; Revision 1; Designer x; Company x;\n'
          'Assembly x; Location x; Device {device};\n')
INPUTS = ['a', 'en', 'clk']
OUTPUTS = ['y', 'z', 'r', 'w']
BODY = '''PIN {0} = a; PIN {1} = en; PIN {2} = clk;
PIN {3} = y; PIN {4} = z; PIN {5} = r; PIN {6} = w;
y = a; y.oe = en;
z = y.io;
r.d = a; r.ck = clk; r.oe = en;
w = r.io;
'''
OFF = 'PROPERTY ATMEL { preassign = keep; pin_keep = off };\n'
# device: pins a, en, clk, y, z, r, w; fitter
DEVICES = {
    'f1502plcc44': ([4, 5, 43, 16, 17, 18, 19], 'fit1502'),
    'f1504plcc44': ([4, 5, 43, 16, 17, 18, 19], 'fit1504'),
    'f1508plcc84': ([4, 5, 83, 15, 16, 17, 18], 'fit1508'),
}
# a en clk, then what the vector gives the pins of y and r: '*' none, '0', '1'
# ('X' drives an unknown level, which the keeper does not take)
STIMULUS = ['0 0 0 * *', '0 1 0 * *', '1 1 C * *', '1 0 0 * *', '1 0 0 0 1',
            '1 0 0 * *', '0 1 C * *', '0 0 0 * *', '1 0 C 1 X', '1 0 0 * *']


def model(keeper):
    kept = {'y': None, 'r': None}
    reg = 0
    rows = []
    for line in STIMULUS:
        a, en, clk, gy, gr = line.split()
        a, en = int(a), int(en)
        if clk == 'C':
            reg = a
        driven = {'y': a, 'r': reg}
        given = {'y': gy, 'r': gr}
        pad = {}
        for name in kept:
            if en:
                pad[name] = driven[name]
            elif given[name] in '01':
                pad[name] = int(given[name])
            elif given[name] == '*' and keeper:
                pad[name] = kept[name]
            else:
                pad[name] = None
            if pad[name] is not None:
                kept[name] = pad[name]
        out = {'y': 'LH'[a] if en else 'Z', 'r': 'LH'[reg] if en else 'Z'}
        out['z'] = 'X' if pad['y'] is None else 'LH'[pad['y']]
        out['w'] = 'X' if pad['r'] is None else 'LH'[pad['r']]
        vector = '%s %s %s %s %s %s %s' % (a, en, clk, gy if gy != '*' else out['y'], out['z'],
                                           gr if gr != '*' else out['r'], out['w'])
        rows.append(vector)
    return rows


def run(tool, args, cwd):
    return subprocess.run([str(bindir / (tool + suffix)), *args], cwd=cwd, env=env,
                          capture_output=True, text=True, timeout=300)


checks = skipped = 0
with tempfile.TemporaryDirectory(prefix='csim_pin_keeper ') as tmp:
    for device, (pins, fitter) in DEVICES.items():
        if not (bindir / (fitter + suffix)).is_file():
            print('%s was not built: %s skipped' % (fitter, device))
            skipped += 1
            continue
        for keeper in (True, False):
            work = Path(tmp) / ('%s-%s' % (device, 'on' if keeper else 'off'))
            work.mkdir()
            (work / 't.pld').write_text(HEADER.format(device=device) + BODY.format(*pins) +
                                        ('' if keeper else OFF))
            p = run('cupl', ['-jax', 't.pld'], work)
            assert p.returncode == 0, (device, p.stdout + p.stderr)
            rows = model(keeper)
            (work / 't.si').write_text(HEADER.format(device=device) +
                                       'ORDER: %s, %%2, %s;\nVECTORS:\n%s\n' % (
                                           ', '.join(INPUTS), ', '.join(OUTPUTS), '\n'.join(rows)))
            p = run('csim', ['-l', 't'], work)
            assert p.returncode == 0, (device, keeper, p.stdout + (work / 't.so').read_text())
            checks += 1

            # The fuse map, stepped with pin levels on the pin numbers
            mapped = work / 'map'
            mapped.mkdir()
            (mapped / 't.jed').write_bytes((work / 't.jed').read_bytes())
            (mapped / 't.si').write_text('ORDER: %s, %%2, %s;\nVECTORS:\n%s\n' % (
                ', '.join('P%d' % pin for pin in pins[:3]),
                ', '.join('P%d' % pin for pin in pins[3:]), '\n'.join(rows)))
            p = run('csim', ['-fl', 't'], mapped)
            assert p.returncode == 0, (device, keeper, p.stdout + (mapped / 't.so').read_text())
            checks += 1

if checks == 0:
    sys.exit(77)
print('csim_pin_keeper: %d checks passed, %d devices skipped' % (checks, skipped))
