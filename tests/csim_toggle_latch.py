#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""T registers and transparent latches simulate alike from the equations
and from the fitted map.

One design on an XC9500, an XC9500XL, an ispMACH 4000 and an ATF1504
entry and on the virtual device: T registers on an active-high and an
active-low pin and on a buried node (one with an asynchronous reset), and
latches on an active-high and an active-low pin and on a buried node
declared active low, with .le from a pin and from a product term. A model
written here gives the signal values: a T register toggles once at each
rising clock edge while .t is 1, a latch follows .l while .le is 1 and
holds while it is 0. csim checks the vectors against the equations of
the design and, as pin levels on the pin numbers, against the fuse map
the fitter wrote (csim -f); the virtual device has no fuse map.

Before, the equations of the XC9500, XC9500XL and ispMACH 4000 entries
toggled a T register on a pin twice at each edge, so it never changed,
and every entry opened the latch of an active-low pin while .le was 0.

Usage: csim_toggle_latch.py <bindir>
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
INPUTS = ['clk', 'en', 'd', 'le', 'rst']
OUTPUTS = ['q', 'r', 'l', 'm', 'y', 'z', 'w', 'v']
LOW = {'r', 'm', 'v'}
BODY = '''PIN {0} = clk; PIN {1} = en; PIN {2} = d; PIN {3} = le; PIN {4} = rst;
PIN {5} = q; PIN {6} = !r; PIN {7} = l; PIN {8} = !m;
PIN {9} = y; PIN {10} = z; PIN {11} = w; PIN {12} = !v;
NODE n; NODE !k;
q.t = en; q.ck = clk; q.ar = rst;
r.t = en; r.ck = clk;
n.t = en & d; n.ck = clk;
l.l = d; l.le = le;
m.l = d; m.le = le & !rst;
k.l = d; k.le = le;
y = q & !r; z = n; w = k; v = m;
'''
# device: pins clk, en, d, le, rst, then q r l m y z w v; fitter
DEVICES = {
    'xc9536pc44': ([5, 1, 2, 3, 4, 11, 12, 13, 14, 18, 19, 20, 22], 'xc95fit'),
    'xc9572xlvq44': ([43, 1, 2, 3, 5, 6, 7, 8, 12, 13, 14, 16, 18], 'xc95fit'),
    'lc4032v-tq44': ([39, 2, 3, 4, 7, 8, 9, 13, 14, 15, 16, 18, 19], 'machfitr'),
    'f1504plcc44': ([43, 4, 5, 6, 8, 16, 17, 18, 19, 20, 21, 24, 25], 'fit1504'),
    'virtual': (list(range(1, 14)), None),
}
# clk en d le rst; every latch is opened by the first vector
STIMULUS = ['0 0 0 1 0', 'C 1 0 1 0', 'C 1 1 1 0', 'C 0 1 0 0', 'C 1 0 0 0',
            '0 0 1 1 0', '0 0 0 1 0', '0 0 1 0 0', 'C 1 0 0 1', 'C 1 1 0 0',
            '0 0 0 0 0', '0 0 1 1 1', 'C 1 1 0 0', 'C 1 1 1 1']


def model(device):
    # The virtual device starts the register of an active-low output with
    # the signal high (sim-overview, preload); the others start low.
    state = {'q': 0, 'r': 1 if device == 'virtual' else 0, 'n': 0, 'l': 0, 'm': 0, 'k': 0}
    rows = []
    for line in STIMULUS:
        clk, en, d, le, rst = line.split()
        en, d, le, rst = int(en), int(d), int(le), int(rst)
        if clk == 'C':
            if en:
                state['q'] ^= 1
                state['r'] ^= 1
            if en and d:
                state['n'] ^= 1
        if rst:
            state['q'] = 0
        if le:
            state['l'] = state['k'] = d
        if le and not rst:
            state['m'] = d
        s = dict(state, y=state['q'] & (1 - state['r']), z=state['n'], w=state['k'], v=state['m'])
        rows.append((line, [s[name] for name in OUTPUTS]))
    return rows


def run(tool, args, cwd):
    return subprocess.run([str(bindir / (tool + suffix)), *args], cwd=cwd, env=env,
                          capture_output=True, text=True, timeout=300)


checks = skipped = 0
with tempfile.TemporaryDirectory(prefix='csim_toggle_latch ') as tmp:
    for device, (pins, fitter) in DEVICES.items():
        if fitter and not (bindir / (fitter + suffix)).is_file():
            print('%s was not built: %s skipped' % (fitter, device))
            skipped += 1
            continue
        work = Path(tmp) / device
        work.mkdir()
        (work / 't.pld').write_text(HEADER.format(device=device) + BODY.format(*pins))
        p = run('cupl', ['-jax' if fitter else '-ax', 't.pld'], work)
        assert p.returncode == 0, (device, p.stdout + p.stderr)
        rows = model(device)

        vectors = ''.join('%s  %s\n' % (given, ''.join('LH'[v] for v in values))
                          for given, values in rows)
        (work / 't.si').write_text(HEADER.format(device=device) + 'ORDER: %s, %%2, %s;\nVECTORS:\n%s' % (
            ', '.join(INPUTS), ', '.join(OUTPUTS), vectors))
        p = run('csim', ['-l', 't'], work)
        assert p.returncode == 0, (device, p.stdout + (work / 't.so').read_text())
        checks += 1
        if not fitter:
            continue

        # The fuse map, stepped with pin levels on the pin numbers
        mapped = work / 'map'
        mapped.mkdir()
        (mapped / 't.jed').write_bytes((work / 't.jed').read_bytes())
        levels = ''.join('%s  %s\n' % (given, ''.join('LH'[v ^ (name in LOW)]
                                                       for name, v in zip(OUTPUTS, values)))
                         for given, values in rows)
        (mapped / 't.si').write_text('ORDER: %s, %%2, %s;\nVECTORS:\n%s' % (
            ', '.join('P%d' % pin for pin in pins[:5]), ', '.join('P%d' % pin for pin in pins[5:]),
            levels))
        p = run('csim', ['-fl', 't'], mapped)
        assert p.returncode == 0, (device, p.stdout + (mapped / 't.so').read_text())
        checks += 1

if checks == 0:
    sys.exit(77)
print('csim_toggle_latch: %d checks passed, %d devices skipped' % (checks, skipped))
