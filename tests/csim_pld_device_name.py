#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""csim -f and jedsim take the pin names of <design>.pld for a device whose
name has a hyphen.

An lc4064ze-tq100 design fitted by machfitr is simulated from its fuse map
with test vectors that name the pins as the .pld does. The DEVICE line is
read with the whole name, so the names are used, and jedsim --equations
lists them. A .pld for another part (lc4064v-tq44) is refused with the
whole name in the message, and the named columns are unknown.

Usage: csim_pld_device_name.py <bindir>
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
suffix = '.exe' if os.name == 'nt' else ''
if not (bindir / ('machfitr' + suffix)).is_file():
    print('machfitr was not built')
    sys.exit(77)
library = bindir.parent / 'share/fusecraft/fusecraft.dl'
env = dict(os.environ, LIBCUPL=str(library))
for key in ('FUSECRAFT_SHARE', 'FUSECRAFT_FITTERS', 'FITTERDIR', 'FUSECRAFT_PLA_XOR'):
    env.pop(key, None)

HEADER = ('Name t; PartNo 1; Date 1/1/26; Revision 1; Designer x; Company x;\n'
          'Assembly x; Location x; Device {device};\n')
BODY = '''PIN 89 = clk; PIN 12 = a; PIN 14 = b; PIN 15 = y; PIN 16 = !q;
y = a & b;
q.d = a; q.ck = clk;
'''
VECTORS = '''ORDER: clk, a, b, %2, y, q;
VECTORS:
0 1 1  HL
C 1 0  LH
C 0 1  LL
C 1 1  HH
'''


def run(tool, args, cwd):
    return subprocess.run([str(bindir / (tool + suffix)), *args], cwd=cwd, env=env,
                          capture_output=True, text=True, timeout=300)


checks = 0
with tempfile.TemporaryDirectory(prefix='csim_pld_device_name ') as tmp:
    work = Path(tmp)
    (work / 't.pld').write_text(HEADER.format(device='lc4064ze-tq100') + BODY)
    p = run('cupl', ['-j', 't.pld'], work)
    assert p.returncode == 0 and (work / 't.jed').is_file(), p.stdout + p.stderr

    # The fuse map without its pin notes: the names come from the .pld only.
    jed = (work / 't.jed').read_text()
    (work / 't.jed').write_text('\n'.join(line for line in jed.split('\n')
                                          if not line.startswith('NOTE PINS')))
    (work / 't.si').write_text(HEADER.format(device='lc4064ze-tq100') + VECTORS)
    for device in ('lc4064ze-tq100', 'LC4064ZE-TQ100 '):
        (work / 't.pld').write_text(HEADER.format(device=device) + BODY)
        p = run('csim', ['-fl', 't'], work)
        listing = (work / 't.so').read_text()
        assert p.returncode == 0, (device, p.stdout + listing)
        assert 'not used' not in p.stdout, (device, p.stdout)
        assert '0004: C11  HH' in listing, (device, listing)
        p = run('jedsim', ['--equations', 't.jed'], work)
        assert p.returncode == 0, (device, p.stdout + p.stderr)
        names = dict(re.findall(r'^ +(\d+) +(!?\w+) +\w+$', p.stdout, re.M))
        assert names == {'12': 'a', '14': 'b', '15': 'y', '16': '!q', '89': 'clk'}, p.stdout
        checks += 2

    # Another part: its pin numbers are not those of the map.
    (work / 't.pld').write_text(HEADER.format(device='lc4064v-tq44') + BODY)
    p = run('csim', ['-fl', 't'], work)
    assert p.returncode != 0, p.stdout
    assert 'pin names of t.pld are not used: they are for device lc4064v-tq44' in p.stdout, p.stdout
    assert 'unknown symbol:  clk' in (work / 't.so').read_text()
    checks += 1

print('csim_pld_device_name: %d checks passed' % checks)
