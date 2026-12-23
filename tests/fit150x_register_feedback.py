#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The ATF150x fitters on registers with an output enable that the design
reads back: fuse maps against the design equations.

The name of a registered output on the right side of an equation is the
register (cupl writes it as <name>.Q); <name>.io is the level at the pin
(<name>.PIN).  The macrocell feeds the register back to the logic separately
from the pin.  For an output with an output enable whose pad the design did
not read too, the fitter used to take the pin for the register: while the
output enable is off the logic read the pin, driven from outside or
floating, instead of the register, and with an output enable that is the
constant 0 the register itself was left out.  Now the register is read
through the macrocell feedback.

Each design is compiled through cupl and the native fitter for the
ATF1502, ATF1504 and ATF1508, in legacy and in extended mode; jedsim steps
the fuse map with random input vectors and every output pin is compared
with the level computed from the design's equations: Z while its output
enable is off (the pin is then driven from outside with a random level,
which a .io feedback reads), else the signal.

    fit150x_register_feedback.py BIN_DIR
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
    # a D register read by another output
    'dff': """\
pin = clk; pin = a; pin = b; pin = c; pin = e;
pin = q; pin = z;
q.d = a & b; q.ck = clk; q.oe = c;
z = q & e;
""",
    # a D register that reads itself
    'toggle': """\
pin = clk; pin = a; pin = c; pin = r;
pin = q;
q.d = !q & a # q & !a; q.ck = clk; q.oe = c; q.ar = r;
""",
    # a T register read by another output
    'tff': """\
pin = clk; pin = a; pin = c; pin = e;
pin = t; pin = z;
t.t = a; t.ck = clk; t.oe = c;
z = t & e # !t & !e;
""",
    # an output enable that is always off: the register is still read
    'disabled': """\
pin = clk; pin = a; pin = b; pin = c;
pin = q; pin = z;
q.d = a & b; q.ck = clk; q.oe = 'b'0;
z = q & c;
""",
    # the register and the pin both read (the pin stays the pin)
    'both': """\
pin = clk; pin = a; pin = b; pin = c; pin = e;
pin = q; pin = z; pin = w;
q.d = a & b; q.ck = clk; q.oe = c;
z = q & e;
w = q.io & !e;
""",
}

RUNS = [(name, d, body) for name, body in DESIGNS.items() for d in DEVICES]


def python_expr(expr):
    expr = re.sub(r"'b'([01])", lambda m: ' True ' if m.group(1) == '1' else ' False ', expr)
    expr = re.sub(r'\b(\w+)\.io\b', r'io_\1', expr)
    return expr.replace('!', ' not ').replace('&', ' and ').replace('#', ' or ') \
        .replace('$', ' != ').strip()


class Design:
    """pins and equations of a design"""

    def __init__(self, text):
        self.pins = {name: num for num, name in re.findall(r'pin\s*(\d*)\s*=\s*(\w+)\s*;', text)}
        self.eqs = {}
        self.source = {}
        for stmt in text.split(';'):
            m = re.fullmatch(r'\s*(\w+)(\.\w+)?\s*=\s*(.*?)\s*', stmt, re.S)
            if m and m.group(1) != 'pin':
                key = (m.group(1), m.group(2) or '')
                self.eqs[key] = compile(python_expr(m.group(3)), str(key), 'eval')
                self.source[key] = m.group(3)
        self.regs = sorted({n for n, ext in self.eqs if ext in ('.d', '.t')})
        self.combs = sorted({n for n, ext in self.eqs if ext == ''})
        self.outputs = self.regs + self.combs
        self.inputs = sorted(n for n in self.pins if n not in self.outputs and n != 'clk')
        # the first vector sets the inputs of a reset or preset
        self.init = {n: True for (y, ext) in self.eqs if ext in ('.ar', '.ap')
                     for n in re.findall(r'\w+', self.source[(y, ext)])}

    def value(self, key, env):
        return bool(eval(self.eqs[key], {}, env))

    def enabled(self, y, env):
        return (y, '.oe') not in self.eqs or self.value((y, '.oe'), env)

    def environment(self, inputs, state, drive):
        """signal values; io_<y> is the level at pin y"""
        env = dict(inputs, **state)
        for r in self.regs:
            env['io_' + r] = state[r] if self.enabled(r, env) else drive[r]
        for y in self.combs:
            env[y] = self.value((y, ''), env)
            env['io_' + y] = env[y] if self.enabled(y, env) else drive[y]
        return env

    def clock(self, inputs, state, drive):
        env = self.environment(inputs, state, drive)
        new = {}
        for r in self.regs:
            if (r, '.ar') in self.eqs and self.value((r, '.ar'), env):
                new[r] = False
            elif (r, '.ap') in self.eqs and self.value((r, '.ap'), env):
                new[r] = True
            elif (r, '.d') in self.eqs:
                new[r] = self.value((r, '.d'), env)
            else:
                new[r] = state[r] != self.value((r, '.t'), env)
        return new

    def levels(self, env):
        return {y: ('H' if env['io_' + y] else 'L') if self.enabled(y, env) else 'Z'
                for y in self.outputs}


def check(bindir, library, work, name, device, body, mode):
    suffix = '.exe' if os.name == 'nt' else ''
    text = f'Name {name}; Device {device};\n' + body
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
    rng = random.Random(f'{name}-{device}-{mode}')
    state = {r: False for r in design.regs}
    commands, expected = [], []
    for i in range(256):
        inputs = {n: rng.random() < 0.5 for n in design.inputs}
        if i == 0:
            inputs.update(design.init)
        drive = {y: rng.random() < 0.5 for y in design.outputs}
        env = design.environment(inputs, state, drive)
        sets = [f'P{pins[n]}={int(v)}' for n, v in inputs.items()]
        sets += [f'P{pins[y]}=' + ('Z' if design.enabled(y, env) else str(int(drive[y])))
                 for y in design.outputs]
        if design.regs:
            sets.append(f'P{pins["clk"]}=0')
            state = design.clock(inputs, state, drive)
        commands.append('set ' + ' '.join(sets))
        commands.append(f'clock P{pins["clk"]}' if design.regs else 'step')
        expected.append((inputs, design.levels(design.environment(inputs, state, drive))))
    r = subprocess.run([str(bindir / ('jedsim' + suffix)), '--no-names', '-d', device,
                        '-u', str(library), 't.jed'], cwd=work,
                       input='\n'.join(commands) + '\nquit\n', capture_output=True, text=True,
                       timeout=300)
    rows = [dict(kv.split('=', 1) for kv in line.split('| out:')[1].split())
            for line in r.stdout.splitlines() if '| out:' in line]
    assert r.returncode == 0 and len(rows) == len(expected), (name, device, mode, r.stderr)
    for (inputs, want), got in zip(expected, rows):
        for y, level in want.items():
            # a pin the fuse map never drives is not listed
            assert got.get(f'P{pins[y]}', 'Z') == level, (
                name, device, mode, y, {n: int(v) for n, v in inputs.items()}, level,
                got.get(f'P{pins[y]}'))


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    checks = 0
    with tempfile.TemporaryDirectory(prefix='fit150x-register-feedback-') as tmp:
        for name, device, body in RUNS:
            for mode in ('legacy', 'extended'):
                check(bindir, library, Path(tmp) / f'{name}-{device}-{mode}', name, device,
                      body, mode)
                checks += 1
    print(f'PASS: {checks} fuse maps match their design equations')


if __name__ == '__main__':
    main()
