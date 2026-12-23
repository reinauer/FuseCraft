#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The ATF150x fitters with register and output controls that are constants:
fuse maps against the design equations.

Each design is compiled through cupl and the native fitter in legacy and in
extended mode; jedsim steps the fuse map with input vectors and clocks, and
every output is compared with the value computed from the design's own
equations.  A control that minimises to a constant either has no effect and
needs nothing in the fuse map (reset or preset 0, clock enable 1, output
enable 1), or it takes effect all the time:

  - reset or preset 1: the register is held at 0 or 1 (a product term
    without literals, the constant 1, drives the reset or preset);
  - clock enable 0: the register keeps its power-up level (the enable term
    is the constant 0);
  - output enable 0: the pin is never driven.

    fit150x_constant_controls.py BIN_DIR
"""
import os
from pathlib import Path
import random
import re
import subprocess
import sys
import tempfile

DESIGNS = {
    'held_f1504': """\
Name held_f1504; Device f1504plcc44;
pin 43 = clk;
pin 4 = i0; pin 5 = i1; pin 6 = i2; pin 8 = i3; pin 9 = i4; pin 11 = i5;
pin 24 = y0; pin 25 = y1; pin 26 = y2; pin 27 = y3; pin 28 = y4; pin 29 = y5;
pin 31 = y6; pin 33 = y7;
y0.d = i1 & i2;
y0.ck = clk;
y0.ar = !i0 # i0;
y1.d = i1 # i2;
y1.ck = clk;
y1.ap = !i0 # i0;
y2.d = i1 & i3 # i2 & !i4 # i3 & i5 # !i1 & i4 # i2 & !i5;
y2.ck = clk;
y2.ar = !i1 # i1;
y2.oe = i0;
y3.d = i1 & i3 # i2 & !i4 # i3 & i5 # !i1 & i4 # i2 & !i5;
y3.ck = clk;
y3.ap = !i2 # i2;
y3.oe = i0;
y4.d = i1;
y4.ck = clk;
y4.ar = i0 & !i0;
y4.ap = i2 & !i2;
y5.d = i2;
y5.ck = clk;
y5.ar = !i4 # i4;
y5.ap = i3 & !i3;
y6.d = y0 # y1 & i3;
y6.ck = clk;
y7 = i4 & !y0 # i5 & y1;
""",
    'enable_f1502': """\
Name enable_f1502; Device f1502plcc44;
pin 43 = clk;
pin 4 = i0; pin 5 = i1; pin 6 = i2; pin 8 = i3; pin 9 = i4;
pin 26 = y0; pin 27 = y1; pin 28 = y2; pin 29 = y3; pin 31 = y4;
y0.d = i1 & i2;
y0.ck = clk;
y0.ce = i0 & !i0;
y1.t = i1;
y1.ck = clk;
y1.ce = i3 & !i3;
y2.d = i1 # i2;
y2.ck = clk;
y2.ce = !i0 # i0;
y3.d = i3;
y3.ck = clk;
y3.ce = i4;
y4 = i4 # y0 # y1;
""",
    'disabled_f1508': """\
Name disabled_f1508; Device f1508plcc84;
pin = clk;
pin = [i0, i1, i2, i3, i4];
pin = [y0, y1, y2, y3, y4];
y0 = i0 & i1;
y0.oe = i2 & !i2;
y1.d = i1 $ i3;
y1.ck = clk;
y1.oe = i3 & !i3;
y2.d = i1 & i4;
y2.ck = clk;
y2.oe = !i0 # i0;
y3 = i0 # i2;
y3.oe = !i4 # i4;
y4.d = i2;
y4.ck = clk;
y4.oe = i0;
""",
}


def python_expr(expr):
    expr = expr.replace('!', ' not ').replace('&', ' and ').replace('#', ' or ')
    return re.sub(r'(\w+)\s*\$\s*(\w+)', r'(\1 ^ \2)', expr).strip()


class Design:
    """the equations of a design: registers with their controls and
    combinational outputs"""

    def __init__(self, text):
        self.device = re.search(r'Device (\w+);', text).group(1)
        self.pins = {n: p for p, n in re.findall(r'pin (\d+) = (\w+);', text)}
        names = re.findall(r'pin = \[([^]]*)\];', text) + re.findall(r'pin = (\w+);', text)
        for group in names:
            for n in group.split(','):
                self.pins.setdefault(n.strip(), None)
        self.inputs = [n for n in self.pins if n.startswith('i')]
        self.eqs = {}
        self.order = []
        for m in re.finditer(r'^(\w+)(\.\w+)? = (.*);$', text, re.M):
            key = (m.group(1), m.group(2) or '')
            self.eqs[key] = compile(python_expr(m.group(3)), key[0], 'eval')
            self.order.append(key)
        self.regs = [n for n, ext in self.order if ext in ('.d', '.t')]
        self.combs = [n for n, ext in self.order if ext == '' and n.startswith('y')]

    def value(self, key, env):
        return bool(eval(self.eqs[key], {}, env))

    def control(self, name, ext, env, default):
        return self.value((name, ext), env) if (name, ext) in self.eqs else default

    def held(self, r, env, q):
        """the register after its asynchronous controls; None when they
        leave it alone"""
        if self.control(r, '.ar', env, False):
            return False
        if self.control(r, '.ap', env, False):
            return True
        return None

    def expected(self, vectors):
        """output levels after each vector and its clock"""
        state = {r: False for r in self.regs}
        rows = []
        for vec in vectors:
            env = dict(vec, **state)
            nxt = {}
            for r in self.regs:
                h = self.held(r, env, state[r])
                if h is not None:
                    nxt[r] = h
                elif not self.control(r, '.ce', env, True):
                    nxt[r] = state[r]
                elif (r, '.t') in self.eqs:
                    nxt[r] = state[r] != self.value((r, '.t'), env)
                else:
                    nxt[r] = self.value((r, '.d'), env)
            state = nxt
            env = dict(vec, **state)
            row = {}
            for y in self.regs + self.combs:
                if not y.startswith('y'):
                    continue
                level = state[y] if y in state else self.value((y, ''), env)
                if not self.control(y, '.oe', env, True):
                    row[y] = 'Z'
                else:
                    row[y] = 'H' if level else 'L'
            rows.append(row)
        return rows


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    checks = 0
    with tempfile.TemporaryDirectory(prefix='fit150x-constctl-') as tmp:
        root = Path(tmp)
        for name, text in DESIGNS.items():
            design = Design(text)
            rng = random.Random(name)
            vectors = [{n: rng.random() < 0.5 for n in design.inputs} for _ in range(256)]
            expected = design.expected(vectors)
            for mode in ('legacy', 'extended'):
                work = root / f'{name}-{mode}'
                work.mkdir()
                (work / 't.pld').write_text(text)
                env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent),
                           FUSECRAFT_FIT150X_MODE=mode)
                env.pop('LIBCUPL', None)
                p = subprocess.run([str(bindir / ('cupl' + suffix)), '-j', '-u', str(library),
                                    't.pld'], cwd=work, env=env, capture_output=True, text=True,
                                   timeout=120)
                out = p.stdout + p.stderr
                assert p.returncode == 0 and 'Design fits successfully' in out, (name, mode, out)
                pins = dict(design.pins)
                for m in re.finditer(r'^(\w+)\s*:\s*(\d+)\s*$', (work / 't.pin').read_text(), re.M):
                    if int(m.group(2)) < 600:
                        pins[m.group(1)] = m.group(2)
                commands = []
                for vec in vectors:
                    commands.append('set ' + ' '.join(f'P{pins[n]}={int(v)}'
                                                      for n, v in vec.items()))
                    commands.append(f'clock P{pins["clk"]}')
                r = subprocess.run([str(bindir / ('jedsim' + suffix)), '--no-names',
                                    '-d', design.device, '-u', str(library), 't.jed'],
                                   cwd=work, input='\n'.join(commands) + '\nquit\n',
                                   capture_output=True, text=True, timeout=300)
                rows = [dict(kv.split('=') for kv in line.split('| out:')[1].split())
                        for line in r.stdout.splitlines() if '| out:' in line]
                assert r.returncode == 0 and len(rows) == len(vectors), (name, mode, r.stderr)
                for vec, want, got in zip(vectors, expected, rows):
                    for y, level in want.items():
                        # a pin whose enable is constant 0 is not an output of the fuse map
                        have = got.get(f'P{pins[y]}', 'Z')
                        assert have == level, (
                            name, mode, y, {n: int(v) for n, v in vec.items()}, level, have)
                checks += 1
    print(f'PASS: {checks} fuse maps match their design equations')


if __name__ == '__main__':
    main()
