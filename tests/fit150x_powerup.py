#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The ATF150x fitters: power-up level of registers, and one macrocell for
an active-low register with an output enable.

The XOR polarity fuse of an ATF150x macrocell also sets the level its
register or latch powers up with: with the sum inverted the storage powers
up 1, else 0.  A design's registers power up 0, so a register's data
function is implemented inverted exactly when the macrocell holds the
complement of the register (an active-low output whose inversion moved in
front of the register), however many product terms either polarity has.
The fitter used to pick the polarity with fewer product terms, so such a
register powered up with the wrong level: an active-high register whose
complement is smaller came up 1, an active-low output whose complement was
pushed in front of the register came up low.

A register or latch with an output enable on an active-low pin takes one
macrocell: the register holds the complement, with the polarity fuse set,
and drives the pin through the enable.  It used to take two in the legacy
mode and with assigned pins (a register and a tri-state of its own).

A register whose data becomes a constant only once the fitter has reduced
it (low_late_const: a D input that is always 1, T inputs that are always 1
or always 0) keeps the polarity of its power-up level too.  It used to be
fitted as the other constant in the uninverted polarity, so it powered up
with the wrong level.

Each design is compiled through cupl and the native fitter for the ATF1502,
ATF1504 and ATF1508, in legacy and in extended mode.  jedsim settles the fuse
map from power-up, without a clock and without a reset, with every output
enable on, and every register output must show the level of a register at 0:
low on an active-high pin, high on an active-low pin.  Then the design is
clocked and checked against the next states, and the .fit report must list
the expected number of macrocells.

    fit150x_powerup.py BIN_DIR
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

DEVICES = ('f1502plcc44', 'f1504plcc44', 'f1508plcc84')

# name: (body, macrocells, [(inputs, {pin: level after a clock edge})])
# Inputs not listed are 0; the output enable input c is always 1.
DESIGNS = {
    # the complement of D has fewer product terms
    'demorgan': ("""\
pin = clk; pin = a; pin = b; pin = q;
q.d = !a # !b; q.ck = clk;
""", 1, [({'a': 1, 'b': 1}, {'q': 'L'}), ({'a': 1}, {'q': 'H'})]),
    # active low on an assigned pin, the complement of D smaller
    'low': ("""\
pin = clk; pin 4 = a; pin 5 = b; pin 24 = !q;
q.d = !a # !b; q.ck = clk;
""", None, [({'a': 1, 'b': 1}, {'q': 'H'}), ({'b': 1}, {'q': 'L'})]),
    # active-low register with a constant data function
    'low_const': ("""\
pin = clk; pin = !q;
q.d = 'b'1; q.ck = clk;
""", None, [({}, {'q': 'L'})]),
    # active-low T register
    'low_t': ("""\
pin = clk; pin = a; pin = !q;
q.t = a; q.ck = clk;
""", 1, [({'a': 1}, {'q': 'L'}), ({}, {'q': 'L'}), ({'a': 1}, {'q': 'H'})]),
    # active-low counter with output enable and reset, on assigned pins; the
    # reset becomes a preset, so the enable comes from a global OE pin
    'counter_oe': ("""\
pin = clk; pin 2 = c; pin 5 = r; pin 24 = !q0; pin 25 = !q1; pin %d = !q2;
q0.d = !q0; q1.d = q1 $ q0; q2.d = q2 $ (q1 & q0);
q0.ck = clk; q1.ck = clk; q2.ck = clk;
q0.oe = c; q1.oe = c; q2.oe = c;
q0.ar = r; q1.ar = r; q2.ar = r;
""", 3, [({}, {'q0': 'L', 'q1': 'H', 'q2': 'H'}), ({}, {'q0': 'H', 'q1': 'L', 'q2': 'H'}),
         ({}, {'q0': 'L', 'q1': 'L', 'q2': 'H'}), ({}, {'q0': 'H', 'q1': 'H', 'q2': 'L'}),
         ({'r': 1}, {'q0': 'H', 'q1': 'H', 'q2': 'H'})]),
    # the same, the fitter places the pins
    'counter_oe_free': ("""\
pin = clk; pin = c; pin = !q0; pin = !q1; pin = !q2;
q0.d = !q0; q1.d = q1 $ q0; q2.d = q2 $ (q1 & q0);
q0.ck = clk; q1.ck = clk; q2.ck = clk;
q0.oe = c; q1.oe = c; q2.oe = c;
""", 3, [({}, {'q0': 'L', 'q1': 'H', 'q2': 'H'}), ({}, {'q0': 'H', 'q1': 'L', 'q2': 'H'}),
         ({}, {'q0': 'L', 'q1': 'L', 'q2': 'H'}), ({}, {'q0': 'H', 'q1': 'H', 'q2': 'L'})]),
    # active-low T register whose toggle function reads a buried node that
    # the fitter implements complemented
    'low_t_node': ("""\
pin = clk; pin = a; pin = b; pin = e; pin = !q; pinnode = n;
n = a # b; q.t = n & e; q.ck = clk;
""", None, [({'a': 1, 'b': 1, 'e': 1}, {'q': 'L'}), ({'a': 1}, {'q': 'L'}), ({'e': 1}, {'q': 'L'}),
            ({'b': 1, 'e': 1}, {'q': 'H'})]),
    # active-low registers whose data the fitter reduces to a constant after
    # it moved the pin's inversion in front of the register: D 1 (q), T 1
    # (t) and T 0 (u)
    'low_late_const': ("""\
pin = clk; pin = a; pin = b; pin = !q; pin = !t; pin = !u; pinnode = m; pinnode = n;
m = a # b; n = a # b;
q.d = a # q # !a & !q; q.ck = clk;
t.t = m # !a & !b; t.ck = clk;
u.t = n & !a & !b; u.ck = clk;
""", None, [({}, {'q': 'L', 't': 'L', 'u': 'H'}), ({}, {'q': 'L', 't': 'H', 'u': 'H'}),
            ({}, {'q': 'L', 't': 'L', 'u': 'H'})]),
    # active-low T register with output enable and preset, assigned pin
    't_oe': ("""\
pin = clk; pin 4 = c; pin 5 = a; pin 6 = s; pin 24 = !q;
q.t = a; q.ck = clk; q.oe = c; q.ap = s;
""", 1, [({'a': 1}, {'q': 'L'}), ({}, {'q': 'L'}), ({'a': 1}, {'q': 'H'}),
         ({'s': 1}, {'q': 'L'})]),
}


def check(bindir, library, work, name, device, mode):
    suffix = '.exe' if os.name == 'nt' else ''
    body, cells, steps = DESIGNS[name]
    if '%d' in body:
        body = body % (27 if device == 'f1508plcc84' else 26)
    work.mkdir()
    (work / 't.pld').write_text(f'Name {name}; Device {device};\n' + body)
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent), FUSECRAFT_FIT150X_MODE=mode)
    env.pop('LIBCUPL', None)
    p = subprocess.run([str(bindir / ('cupl' + suffix)), '-j', '-u', str(library), 't.pld'],
                       cwd=work, env=env, capture_output=True, text=True, timeout=120)
    out = p.stdout + p.stderr
    where = (name, device, mode)
    assert p.returncode == 0 and 'Design fits successfully' in out, (where, out)
    report = (work / 't.fit').read_text()
    if cells is not None:
        used = int(re.search(r'Total Nodes\+FB/MCells\s+(\d+)/', report).group(1))
        assert used == cells, (where, 'macrocells', used, cells)
    pins = {}
    for m in re.finditer(r'^(\w+)\s*:\s*(\d+)\s*$', (work / 't.pin').read_text(), re.M):
        if int(m.group(2)) < 600:
            pins[m.group(1)] = m.group(2)
    regs = sorted({n for n in re.findall(r'^(\w+)\.[dt]\s*=', body, re.M)})
    low = set(re.findall(r'pin\s*\d*\s*=\s*!(\w+)', body))
    # an input that no function reads has no pin
    inputs = [n for n in re.findall(r'pin\s*\d*\s*=\s*(\w+)\s*;', body)
              if n != 'clk' and n not in regs and n in pins]

    def drive(values):
        return 'set ' + ' '.join(f'P{pins[n]}={1 if n == "c" else values.get(n, 0)}'
                                 for n in inputs) + f' P{pins["clk"]}=0'
    commands = [drive({}), 'step']
    expected = [{r: 'H' if r in low else 'L' for r in regs}]
    for values, levels in steps:
        commands += [drive(values), f'clock P{pins["clk"]}']
        expected.append(levels)
    r = subprocess.run([str(bindir / ('jedsim' + suffix)), '--no-names', '-d', device,
                        '-u', str(library), 't.jed'], cwd=work,
                       input='\n'.join(commands) + '\nquit\n', capture_output=True, text=True,
                       timeout=120)
    rows = [dict(kv.split('=', 1) for kv in line.split('| out:')[1].split())
            for line in r.stdout.splitlines() if '| out:' in line]
    assert r.returncode == 0 and len(rows) == len(expected), (where, r.stdout, r.stderr)
    for step, (want, got) in enumerate(zip(expected, rows)):
        for y, level in want.items():
            assert got.get(f'P{pins[y]}') == level, (
                where, 'power-up' if step == 0 else f'after clock {step}', y, level,
                got.get(f'P{pins[y]}'))


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    checks = 0
    with tempfile.TemporaryDirectory(prefix='fit150x-powerup-') as tmp:
        for name in DESIGNS:
            for device in DEVICES:
                for mode in ('legacy', 'extended'):
                    check(bindir, library, Path(tmp) / f'{name}-{device}-{mode}', name, device,
                          mode)
                    checks += 1
    print(f'PASS: {checks} fuse maps power up and step as their designs, '
          'in the expected number of macrocells')


if __name__ == '__main__':
    main()
