#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The ATF150x fitters: a node that no function reads takes no pin.

A PINNODE whose function nothing reads (it is not an input of the PLA, for
instance after cupl removed the only use of it) is left out in a design with
registers, as is every local without readers.  In a design without
registers it was an output of its own: the fitter gave it a pin, with the
output enabled, so the fuse map drove a pin the design does not declare.

Each design is compiled through cupl and the native fitter for the ATF1502,
ATF1504 and ATF1508, in legacy and in extended mode.  The node must not be
in the .pin file, the report must count only the macrocells of the
design's outputs, and jedsim must see no output but those.

    fit150x_unread_node.py BIN_DIR
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

DEVICES = ('f1502plcc44', 'f1504plcc44', 'f1508plcc84')

# name: (body, output pins)
DESIGNS = {
    # a node that copies an input
    'copy': ("""\
pin = a; pin = b; pin = c; pin = y; pinnode = n;
n = a;
y = b & c;
""", {'y'}),
    # a node with logic of its own
    'logic': ("""\
pin = a; pin = b; pin = c; pin = y; pinnode = n;
n = a & b;
y = b # c;
""", {'y'}),
    # the only use of the node cancels out
    'cancelled': ("""\
pin = a; pin = b; pin = c; pin = d; pin = y; pin = z; pinnode = n;
n = a;
y = b & c # n & !n & d;
z = c $ d;
""", {'y', 'z'}),
}


def check(bindir, library, work, name, device, mode):
    suffix = '.exe' if os.name == 'nt' else ''
    body, outputs = DESIGNS[name]
    work.mkdir()
    (work / 't.pld').write_text(f'Name {name}; Device {device};\n' + body)
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent), FUSECRAFT_FIT150X_MODE=mode)
    env.pop('LIBCUPL', None)
    p = subprocess.run([str(bindir / ('cupl' + suffix)), '-j', '-u', str(library), 't.pld'],
                       cwd=work, env=env, capture_output=True, text=True, timeout=120)
    out = p.stdout + p.stderr
    where = (name, device, mode)
    assert p.returncode == 0 and 'Design fits successfully' in out, (where, out)
    pins = {}
    for m in re.finditer(r'^(\w+)\s*:\s*(\d+)\s*$', (work / 't.pin').read_text(), re.M):
        pins[m.group(1)] = m.group(2)
    assert 'n' not in pins, (where, 'node n has a pin', pins['n'])
    report = (work / 't.fit').read_text()
    used = int(re.search(r'Total Nodes\+FB/MCells\s+(\d+)/', report).group(1))
    assert used == len(outputs), (where, 'macrocells', used, len(outputs))
    r = subprocess.run([str(bindir / ('jedsim' + suffix)), '--no-names', '-d', device,
                        '-u', str(library), 't.jed'], cwd=work, input='step\nquit\n',
                       capture_output=True, text=True, timeout=120)
    rows = [line.split('| out:')[1].split() for line in r.stdout.splitlines() if '| out:' in line]
    assert r.returncode == 0 and len(rows) == 1, (where, r.stdout, r.stderr)
    driven = {kv.split('=', 1)[0] for kv in rows[0]}
    assert driven == {f'P{pins[y]}' for y in outputs}, (where, 'outputs', sorted(driven))


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    checks = 0
    with tempfile.TemporaryDirectory(prefix='fit150x-unread-node-') as tmp:
        for name in DESIGNS:
            for device in DEVICES:
                for mode in ('legacy', 'extended'):
                    check(bindir, library, Path(tmp) / f'{name}-{device}-{mode}', name, device,
                          mode)
                    checks += 1
    print(f'PASS: {checks} fits give an unread node no pin')


if __name__ == '__main__':
    main()
