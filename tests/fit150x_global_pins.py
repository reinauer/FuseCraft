#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The ATF150x fitters: the global clock, clear and OE pins of every package.

Each package has four dedicated inputs (GCLK1, OE1, GCLR, OE2/GCLK2) and
an I/O pin that is also GCLK3.  For every ATF1502, ATF1504 and ATF1508
package of the device library, in legacy and in extended mode, a design
with a register on each global clock pin, a global clear and a global OE
is fitted, and jedsim clocks it:

- a rising edge of GCLK1, GCLK2 and GCLK3 loads only the register on it;
- GCLR clears the register that uses it, OE1 and OE2 disable the outputs
  that use them;
- the report lists the four dedicated inputs with their pins.

The fuse map selects a global clock, clear or OE by its index; the pins
behind the indexes are those of the package.  The ATF1508 in the 68-pin
PLCC had the dedicated inputs of the 84-pin PLCC (84 and 83 for OE1 and
GCLK1): jedsim saw no pin behind GCLK1 and OE1, and the report listed
pins the package does not have.

    fit150x_global_pins.py BIN_DIR
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

# GCLK1, OE2/GCLK2, GCLK3, OE1, GCLR of each package
PACKAGES = {
    'plcc44': (43, 2, 41, 44, 1),
    'tqfp44': (37, 40, 35, 38, 39),
    'plcc68': (67, 2, 65, 68, 1),
    'plcc84': (83, 2, 81, 84, 1),
    'qfp100': (89, 92, 87, 90, 91),
    'tqfp100': (87, 90, 85, 88, 89),
    'pqfp160': (139, 142, 137, 140, 141),
}

DEVICES = {
    '1502': ('plcc44', 'tqfp44'),
    '1504': ('plcc44', 'tqfp44', 'plcc68', 'plcc84', 'qfp100', 'tqfp100'),
    '1508': ('plcc68', 'plcc84', 'qfp100', 'tqfp100', 'pqfp160'),
}

HEADER = ('Name g; PartNo 0; Date 0; Revision 0; Designer x; Company x; Assembly x;\n'
          'Location x; Device {device};\n')

# three registers on the three global clocks; the first one is cleared by
# GCLR and enabled by OE1
CLOCKS = """\
PIN {gclk1} = c1; PIN {gclk2} = c2; PIN {gclk3} = c3; PIN {oe1} = e1; PIN {gclr} = r;
PIN = d; PIN = q1; PIN = q2; PIN = q3;
q1.d = d; q1.ck = c1; q1.ar = r; q1.oe = e1;
q2.d = d; q2.ck = c2;
q3.d = d; q3.ck = c3;
"""

# an output enabled by OE2
ENABLE = """\
PIN {gclk2} = e2; PIN = a; PIN = y;
y = a; y.oe = e2;
"""


def run(cmd, work, env, stdin=None):
    return subprocess.run(cmd, cwd=work, env=env, input=stdin, capture_output=True, text=True,
                          timeout=120)


def fit(bindir, library, work, device, mode, body, pins):
    suffix = '.exe' if os.name == 'nt' else ''
    work.mkdir()
    (work / 'g.pld').write_text(HEADER.format(device=device) + body.format(**pins))
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent), FUSECRAFT_FIT150X_MODE=mode)
    env.pop('LIBCUPL', None)
    p = run([str(bindir / ('cupl' + suffix)), '-j', '-u', str(library), 'g.pld'], work, env)
    out = p.stdout + p.stderr
    assert p.returncode == 0 and 'Design fits successfully' in out, (work.name, out)
    placed = {}
    for m in re.finditer(r'^(\w+)\s*:\s*(\d+)\s*$', (work / 'g.pin').read_text(), re.M):
        placed[m.group(1)] = 'P' + m.group(2)
    return env, placed


def simulate(bindir, library, work, env, device, script):
    """Run the jedsim commands; return the outputs of every 'show'."""
    suffix = '.exe' if os.name == 'nt' else ''
    commands = []
    for line in script:
        commands += [line, 'show'] if not line.startswith('set') else [line]
    p = run([str(bindir / ('jedsim' + suffix)), '--no-names', '-d', device, '-u', str(library),
             'g.jed'], work, env, '\n'.join(commands + ['quit']) + '\n')
    assert p.returncode == 0, (work.name, p.stdout, p.stderr)
    rows = []
    for line in p.stdout.splitlines():
        if '| out:' in line:
            rows.append(dict(kv.split('=', 1) for kv in line.split('| out:')[1].split()))
    # each command but 'set' prints its transition, and 'show' prints it again
    return rows[1::2]


def check_clocks(bindir, library, work, device, mode, pins):
    env, at = fit(bindir, library, work, device, mode, CLOCKS, pins)
    where = (device, mode)
    for name, pin in (('c1', 'gclk1'), ('c2', 'gclk2'), ('c3', 'gclk3'), ('e1', 'oe1'),
                      ('r', 'gclr')):
        assert at[name] == f'P{pins[pin]}', (where, name, at[name])
    q1, q2, q3 = at['q1'], at['q2'], at['q3']
    c1, c2, c3, e1, r, d = at['c1'], at['c2'], at['c3'], at['e1'], at['r'], at['d']
    rows = simulate(bindir, library, work, env, device, [
        f'set {d}=1 {r}=0 {e1}=1 {c1}=0 {c2}=0 {c3}=0', 'step',
        f'clock {c1}', f'clock {c2}', f'clock {c3}',
        f'set {r}=1', 'step', f'set {e1}=0', 'step'])
    want = [('L', 'L', 'L'), ('H', 'L', 'L'), ('H', 'H', 'L'), ('H', 'H', 'H'),
            ('L', 'H', 'H'), ('Z', 'H', 'H')]
    got = [(row.get(q1), row.get(q2), row.get(q3)) for row in rows]
    assert got == want, (where, 'q1 q2 q3', got, want)
    # the report lists the dedicated inputs with the package's pins
    dedicated = re.findall(r'^MC0\s+(\d+)', (work / 'g.fit').read_text(), re.M)
    expected = sorted((pins['gclk1'], pins['gclk2'], pins['oe1'], pins['gclr']))
    assert sorted(int(p) for p in dedicated) == expected, (where, 'MC0 pins', dedicated)


def check_enable(bindir, library, work, device, mode, pins):
    env, at = fit(bindir, library, work, device, mode, ENABLE, pins)
    where = (device, mode)
    assert at['e2'] == f'P{pins["gclk2"]}', (where, 'e2', at['e2'])
    y, a, e2 = at['y'], at['a'], at['e2']
    rows = simulate(bindir, library, work, env, device, [
        f'set {a}=1 {e2}=1', 'step', f'set {a}=0', 'step', f'set {e2}=0', 'step'])
    got = [row.get(y) for row in rows]
    assert got == ['H', 'L', 'Z'], (where, 'y', got)


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    checks = 0
    with tempfile.TemporaryDirectory(prefix='fit150x-global-pins-') as tmp:
        for family, packages in DEVICES.items():
            for package in packages:
                gclk1, gclk2, gclk3, oe1, gclr = PACKAGES[package]
                pins = dict(gclk1=gclk1, gclk2=gclk2, gclk3=gclk3, oe1=oe1, gclr=gclr)
                for device in (f'f{family}{package}', f'f{family}isp{package}'):
                    for mode in ('legacy', 'extended'):
                        base = Path(tmp) / f'{device}-{mode}'
                        check_clocks(bindir, library, Path(f'{base}-clocks'), device, mode, pins)
                        check_enable(bindir, library, Path(f'{base}-oe2'), device, mode, pins)
                        checks += 2
    print(f'PASS: {checks} fits use the global clock, clear and OE pins of their package')


if __name__ == '__main__':
    main()
