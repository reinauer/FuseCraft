#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The ATF150x fitters on buried registers that share a macrocell with a
combinational output (logic doubling): fuse maps against the design
equations.

With logic_doubling on, a buried register whose data input is a single
product term can go into the macrocell of a combinational output.  Product
term 2 then feeds the register directly.  That path does not take the term
out of the macrocell's sum: unless the term is steered to the XOR, the
combinational output is ORed with the register's data input.  Steered to
the XOR, the term inverts the output where the XOR would otherwise invert
it, and the register gets the term uninverted: an active-low output, or a
register whose data input is kept as its complement, cannot share the
macrocell.

Each design is compiled through cupl and the native fitter for the
ATF1502, ATF1504 and ATF1508, in legacy and in extended mode; jedsim steps
the fuse map with random input vectors and every output pin is compared
with the level computed from the design's equations (complemented on an
active-low pin).  The test also checks that logic doubling put at least one
register beside a combinational output in the designs made for it, so that
they cover that case.

    fit150x_doubled_register.py BIN_DIR
"""
import os
from pathlib import Path
import random
import re
import subprocess
import sys
import tempfile

DEVICES = ('f1502plcc44', 'f1504plcc44', 'f1508plcc84')

DESIGNS = {
    # D registers, each output reads two of them
    'dff': """\
pin = clk; pin = a0; pin = a1; pin = a2; pin = a3;
pinnode = q0; pinnode = q1; pinnode = q2; pinnode = q3; pinnode = q4; pinnode = q5;
pin = y0; pin = y1; pin = y2; pin = y3; pin = y4; pin = y5;
q0.d = a0; q1.d = a1; q2.d = a2; q3.d = a3; q4.d = !a0; q5.d = a1 & !a2;
q0.ck = clk; q1.ck = clk; q2.ck = clk; q3.ck = clk; q4.ck = clk; q5.ck = clk;
y0 = q0 & a1 # q3 & !a2;
y1 = q1 & a2 # q4 & !a3;
y2 = q2 & a3 # q5 & !a0;
y3 = q3 & a0 # q0 & !a1;
y4 = q4 & a1 # q1 & !a2;
y5 = q5 & a2 # q2 & !a3;
""",
    # T registers: data input !q with the toggle as clock enable
    'tff': """\
pin = clk; pin = a0; pin = a1; pin = a2; pin = a3;
pinnode = t0; pinnode = t1; pinnode = t2; pinnode = t3;
pin = y0; pin = y1; pin = y2; pin = y3;
t0.t = a0; t1.t = a1; t2.t = a2; t3.t = a3;
t0.ck = clk; t1.ck = clk; t2.ck = clk; t3.ck = clk;
y0 = t0 & a1;
y1 = t1 & a2;
y2 = t2 & a3;
y3 = t3 & a0;
""",
    # active-low outputs: the XOR that would invert them is what takes a
    # register's product term out of the sum, so no register goes beside them
    'active_low': """\
pin = clk; pin = a0; pin = a1; pin = a2; pin = a3;
pinnode = q0; pinnode = q1; pinnode = q2; pinnode = q3; pinnode = q4; pinnode = q5;
pin = !y0; pin = !y1; pin = !y2; pin = !y3; pin = !y4; pin = !y5;
q0.d = a0; q1.d = a1; q2.d = a2; q3.d = a3; q4.d = !a0; q5.d = a1 & !a2;
q0.ck = clk; q1.ck = clk; q2.ck = clk; q3.ck = clk; q4.ck = clk; q5.ck = clk;
y0 = q0 & a1 # q3 & !a2;
y1 = q1 & a2 # q4 & !a3;
y2 = q2 & a3 # q5 & !a0;
y3 = q3 & a0 # q0 & !a1;
y4 = q4 & a1 # q1 & !a2;
y5 = q5 & a2 # q2 & !a3;
""",
    # data inputs whose complement is one product term: product term 2
    # cannot feed them inverted
    'complement_d': """\
pin = clk; pin = a0; pin = a1; pin = a2; pin = a3;
pinnode = q0; pinnode = q1; pinnode = q2; pinnode = q3; pinnode = q4; pinnode = q5;
pin = y0; pin = y1; pin = y2; pin = y3; pin = y4; pin = y5;
q0.d = a0 # a1; q1.d = a1 # a2; q2.d = a2 # a3; q3.d = a3 # a0; q4.d = !a0 # a2; q5.d = a1 # !a2;
q0.ck = clk; q1.ck = clk; q2.ck = clk; q3.ck = clk; q4.ck = clk; q5.ck = clk;
y0 = q0 & a1 # q3 & !a2;
y1 = q1 & a2 # q4 & !a3;
y2 = q2 & a3 # q5 & !a0;
y3 = q3 & a0 # q0 & !a1;
y4 = q4 & a1 # q1 & !a2;
y5 = q5 & a2 # q2 & !a3;
""",
}

# the designs that must put a register beside an output
DOUBLED = ('dff', 'tff')


def python_expr(expr):
    return expr.replace('!', ' not ').replace('&', ' and ').replace('#', ' or ').strip()


class Design:
    """pins, active-low pins and equations of a design"""

    def __init__(self, text):
        self.pins = {}
        self.low = set()
        for kind, num, bang, name in re.findall(r'(pin|pinnode)\s*(\d*)\s*=\s*(!?)(\w+)\s*;', text):
            if kind == 'pin':
                self.pins[name] = num
            if bang:
                self.low.add(name)
        self.eqs = {}
        for stmt in text.split(';'):
            m = re.fullmatch(r'\s*(\w+)(\.\w+)?\s*=\s*(.*?)\s*', stmt, re.S)
            if m and m.group(1) not in ('pin', 'pinnode'):
                key = (m.group(1), m.group(2) or '')
                self.eqs[key] = compile(python_expr(m.group(3)), str(key), 'eval')
        self.regs = sorted({n for n, ext in self.eqs if ext in ('.d', '.t')})
        self.combs = sorted({n for n, ext in self.eqs if ext == ''})
        self.inputs = sorted(n for n in self.pins
                             if n not in self.regs and n not in self.combs and n != 'clk')

    def value(self, key, env):
        return bool(eval(self.eqs[key], {}, env))

    def clock(self, inputs, state):
        env = dict(inputs, **state)
        return {r: self.value((r, '.d'), env) if (r, '.d') in self.eqs
                else state[r] != self.value((r, '.t'), env) for r in self.regs}

    def levels(self, inputs, state):
        env = dict(inputs, **state)
        return {y: 'H' if self.value((y, ''), env) != (y in self.low) else 'L'
                for y in self.combs}


def check(bindir, library, work, name, device, body, mode):
    """fits the design; returns the number of registers beside a
    combinational output"""
    suffix = '.exe' if os.name == 'nt' else ''
    text = (f'Name {name}; Device {device};\n'
            'PROPERTY ATMEL { logic_doubling = on };\n' + body)
    design = Design(body)
    work.mkdir()
    (work / 't.pld').write_text(text)
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent), FUSECRAFT_FIT150X_MODE=mode)
    env.pop('LIBCUPL', None)
    p = subprocess.run([str(bindir / ('cupl' + suffix)), '-j', '-u', str(library), 't.pld'],
                       cwd=work, env=env, capture_output=True, text=True, timeout=120)
    out = p.stdout + p.stderr
    assert p.returncode == 0 and 'Design fits successfully' in out, (name, device, mode, out)
    pins = dict(design.pins)
    for m in re.finditer(r'^(\w+)\s*:\s*(\d+)\s*$', (work / 't.pin').read_text(), re.M):
        if m.group(1) in pins and int(m.group(2)) < 600:
            pins[m.group(1)] = m.group(2)
    # the macrocells of the combinational outputs, from the fitter's report
    fit = (work / 't.fit').read_text(errors='replace')
    doubled = 0
    for y in design.combs:
        m = re.search(r'^\s*MC(\d+)\s+%s\s+.*$' % pins[y], fit, re.M)
        if m and any(re.search(r'\b%s\b' % r, m.group(0)) for r in design.regs):
            doubled += 1
    r = subprocess.run([str(bindir / ('jedsim' + suffix)), '--equations', '-d', device,
                        '-u', str(library), 't.jed'], cwd=work, capture_output=True, text=True,
                       timeout=300)
    assert r.returncode == 0, (name, device, mode, r.stderr)
    rng = random.Random(f'{name}-{device}-{mode}')
    # power-up: every register low
    state = {r: False for r in design.regs}
    commands, expected = [], []
    for _ in range(256):
        inputs = {n: rng.random() < 0.5 for n in design.inputs}
        sets = [f'P{pins[n]}={int(v)}' for n, v in inputs.items()]
        sets.append(f'P{pins["clk"]}=0')
        commands.append('set ' + ' '.join(sets))
        commands.append(f'clock P{pins["clk"]}')
        state = design.clock(inputs, state)
        expected.append((inputs, design.levels(inputs, state)))
    r = subprocess.run([str(bindir / ('jedsim' + suffix)), '--no-names', '-d', device,
                        '-u', str(library), 't.jed'], cwd=work,
                       input='\n'.join(commands) + '\nquit\n', capture_output=True, text=True,
                       timeout=300)
    rows = [dict(kv.split('=', 1) for kv in line.split('| out:')[1].split())
            for line in r.stdout.splitlines() if '| out:' in line]
    assert r.returncode == 0 and len(rows) == len(expected), (name, device, mode, r.stderr)
    for (inputs, want), got in zip(expected, rows):
        for y, level in want.items():
            assert got.get(f'P{pins[y]}') == level, (
                name, device, mode, y, {n: int(v) for n, v in inputs.items()}, level,
                got.get(f'P{pins[y]}'))
    return doubled


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    checks = 0
    with tempfile.TemporaryDirectory(prefix='fit150x-doubled-register-') as tmp:
        for name, body in DESIGNS.items():
            for device in DEVICES:
                for mode in ('legacy', 'extended'):
                    doubled = check(bindir, library, Path(tmp) / f'{name}-{device}-{mode}',
                                    name, device, body, mode)
                    assert doubled or name not in DOUBLED, (
                        name, device, mode, 'no register beside an output')
                    checks += 1
    print(f'PASS: {checks} fuse maps match their design equations')


if __name__ == '__main__':
    main()
