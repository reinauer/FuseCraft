#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The ATF150x fitters where they complement logic: fuse maps against the
design equations.

Each design is compiled through cupl and the native fitter in legacy and in
extended mode; jedsim steps the fuse map with input vectors, and every output
is compared with the value computed from the design's own equations.  The
designs cover the ways the fitter used to write logic that differed from
the design:

  - a function implemented complemented that minimised to a constant: the
    constant was written without the complement (const_output: y6 is
    always 1, the fuse map gave 0; const_register: a D input);
  - a node that is a sum of literals and a tautology, taken as a foldback
    term: its complement, constant 0, was not substituted into products that
    used the node uncomplemented, and the fuse map gave such a use the
    foldback line itself (tautology_node);
  - a control term (output enable, reset) that is a sum of literals is made
    the complement of a new foldback node; a user of the control signal that
    took it complemented was left with the node uncomplemented, which the
    foldback line cannot give (ctrl_sum_oe, ctrl_sum_ar);
  - a node that is a sum of literals, implemented complemented as a product
    and so taken as a foldback term, was read uncomplemented by its users
    when a later function's complement was a single literal: the functions
    after that one were not looked at, and the node was not given back its
    polarity (foldback_reader: y4 read the foldback line inverted);
  - a node whose sum of products is too large to multiply out is
    implemented complemented; when the complements of the functions did not
    come out in the same shape as the functions, the node kept that
    polarity, and a later step put its function into its only user as it is
    (hoisted_node: y read the complement of n);
  - the data function of a register on an active-low pin, which holds the
    complement of its state, too large to multiply out and so implemented
    as the complement of its sum: it was given polarity -1, which it already
    had, instead of the other one, so the register took the inverted data
    (split_register: y0 inverted after the first clock).

    fit150x_complement.py BIN_DIR
"""
import itertools
import os
from pathlib import Path
import random
import re
import subprocess
import sys
import tempfile

DESIGNS = {
    # y6 = n3 # ... # i3 where n3 contains !i3: y6 is the constant 1
    'const_output': """\
Name const_output; Device f1504plcc44;
pin 4 = i0; pin 5 = i1; pin 6 = i2; pin 8 = i3; pin 9 = i4; pin 11 = i5;
pin 12 = i6; pin 14 = i7; pin 16 = i8; pin 17 = i9; pin 18 = i10; pin 19 = i11;
pin 20 = i12;
pinnode = n0; pinnode = n1; pinnode = n2; pinnode = n3; pinnode = n4; pinnode = n5;
pin 34 = y6;
n0 = !i6 & i3;
n1 = i10 # !i10 # i4;
n2 = i11 & i6 # i6 # !i10 & i2 & !n1 # i6;
n3 = n2 & i2 # n0 & !n2 & !i1 # i8 & !i2 # !n2 # !i3;
n4 = i4 & i10 & !n1 & n1;
n5 = !i6 # n3 # i1 # !n3;
y6 = n3 # n4 & !n5 & !i1 & i2 # i3 # i0 # !i1 & !i11 & !i6;
""",
    # registered outputs whose D inputs are constants of complemented functions
    'const_register': """\
Name const_register; Device f1502plcc44;
pin 43 = clk;
pin 4 = i0; pin 5 = i1; pin 6 = i2; pin 8 = i3; pin 9 = i4; pin 11 = i5;
pin 26 = y0; pin 27 = y1; pin 28 = y2; pin 29 = y3; pin 31 = y4; pin 33 = y5;
pin 34 = y6;
pinnode = n0; pinnode = n1; pinnode = n2; pinnode = n3; pinnode = n4; pinnode = n5;
pinnode = n6; pinnode = n7; pinnode = n8; pinnode = n9; pinnode = n10; pinnode = n11;
n0 = i4 # !i3 # i3;
n1 = !i0 # i3 # !n0;
n2 = i2 & !i4 & i3 & i1;
n3 = !i2 & i2 # n1 # n2 & !n2 & !i1 # i1 & i3 # !n2 # i0 & !i5 & i0;
n4 = !i5 & !n1 & !n1;
n5 = !i2 # n3 & !n1 # !n1 # !i4 # i2 & n0 & !n0 # n3;
n6 = !i1 & !i5;
n7 = !i3 # !n5 # !i3 # n6 & i5;
n8 = !i1 # i0 & !n4 & n3 # n1 # i4 & !i2 # !i2 & n5;
n9 = !n6 # n1 # n7;
n10 = n9 & n2 & !n2;
n11 = !i0 # !n6 # i0;
y0.d = !n4 & !n6 & n5 & n8 # n5 & !n6 # !n1 & n10 & !n4 # i0 & !n2 # n1 & n11 & !i4 # !i0 & n0 & i0 # n8 # !n6 & !n9 # n5 # !i0 & !i2 & !n8 & !n7 # !n8 & !n8 & !i0 # n6;
y0.ck = clk;
y0.ar = i3 # i0;
y1.d = n3;
y1.ck = clk;
y2.d = !n11 # !n3 & !i4 & !n3 & !i1 # n10 # !n11 & !i5 # !n3 & n3 & i1 # !i5 & n5 & !n2 # !n4 & !n8 # !n4 & n2 & i3 & n10 # !n2 # n11 & !n6 & i5 & !n3 # !i1 # i5 & n9 & n11 & n1;
y2.ck = clk;
y3.d = !n0 & !i2 & !n1 # !n10 & n10 & n10 # !n11 & n11 & !n8 & n7 # n8 # n6 # !n3 & !i5 & n7 & n11 # !n2 # i5 & !n1;
y3.ck = clk;
y3.oe = i1 # !i2;
y4 = !n0 & !n7 & n9 # !n8 & !n2 & !i0 # !n2 & n2 & !n9 & !n7 # !i3 & !n11 & n1 # n8 & !i5 # !i4 # !i3 & !n6 & !i0;
y5.d = i1 & !i5;
y5.ck = clk;
y5.ar = !i1 # i3;
y5.oe = i3 # !i4;
y6 = n2 & n1 & !n5 # !n11 & n9 & n10 # !n8 & i4 & !n2 # i0 & n5 # i4 & n6 # !n8 & n5 & !i5 & !n7 # n11 & !n11;
""",
    # n4 is always 1, so y0 = i1 & i7
    'tautology_node': """\
Name tautology_node; Device f1502plcc44;
pin 4 = i0; pin 5 = i1; pin 6 = i2; pin 8 = i3; pin 9 = i4; pin 11 = i5;
pin 12 = i6; pin 14 = i7; pin 16 = i8;
pin 26 = y0; pin 27 = y1;
pinnode = n3; pinnode = n4; pinnode = n8;
n3 = !i6 # !i5 # !i3;
n4 = i4 # i3 # n3;
n8 = i5 # !i0 # !i8;
y0 = n8 & !n4 # i1 & i7;
y1 = n8 & i2 # !n8 & i6;
""",
    # a chip select drives an output enable and is used complemented
    'ctrl_sum_oe': """\
Name ctrl_sum_oe; Device f1504plcc44;
pin 4 = i0; pin 5 = i1; pin 6 = i2; pin 8 = i3;
pin 26 = y0; pin 27 = y1;
pinnode = n0;
n0 = i2 # i3;
y0 = i0;
y0.oe = n0;
y1 = !n0 & i1;
""",
    # the same with an asynchronous reset
    'ctrl_sum_ar': """\
Name ctrl_sum_ar; Device f1504plcc44;
pin 43 = clk;
pin 4 = i0; pin 5 = i1; pin 6 = i2; pin 8 = i3;
pin 26 = y0; pin 27 = y1;
pinnode = n0;
n0 = i2 # i3;
y0.d = i0;
y0.ck = clk;
y0.ar = n0;
y1 = !n0 & i1;
""",
    # n1 is the product !(i0 & i3); the active-low y3 has the complement !i0
    'foldback_reader': """\
Name foldback_reader; Device f1504plcc84;
pin 83 = clk;
pin 4 = i0; pin 5 = i1; pin 6 = i2; pin 8 = i3; pin 9 = i4;
pin 10 = y1; pin 11 = y2; pin 12 = !y3; pin 15 = y4;
pinnode = n0; pinnode = n1;
n0 = i1;
n1 = !i3 # !i0;
y1.d = i2;
y1.ck = clk;
y2.d = i4;
y2.ck = clk;
y3 = i0 & !n1 # i0 & i1 & !i2 # i0 & !i1 & i2 # i0 & !i1 & !n0 # i0 & i1 & n0 # i0 & y1 & !y2;
y4 = n1 & i2 # !n1 & i4;
""",
    # n is the complement of six products that all hold i0: in XOR form it
    # is the complement of a sum whose own complement multiplies out to more
    # than 50 products, so the node is implemented complemented, and y,
    # which reads it with i0, makes the complements of the functions differ
    # in shape from the functions
    'hoisted_node': """\
Name hoisted_node; Device f1504plcc84;
PROPERTY FUSECRAFT { xor_form = on; };
pin 4 = i0; pin 5 = i1; pin 6 = i2; pin 8 = i3; pin 9 = i4; pin 10 = i5;
pin 11 = i6; pin 12 = i7; pin 15 = i8; pin 16 = i9; pin 17 = i10; pin 18 = i11;
pin 20 = i12; pin 21 = i13; pin 22 = y;
pinnode = n;
n = (i0 & i1 & i2 # i0 & i3 & i4 # i0 & i5 & i6 # i0 & i7 & i8 # i0 & i9 & i10 # i0 & i11 & i12) $ (i13 # !i13);
y = n # i0 & i13;
""",
    # !n0 is a product of three sums of four literals, too many terms to be
    # multiplied out; the active-low y0 holds its complement n0
    'split_register': """\
Name split_register; Device f1504plcc84;
pin 83 = clk;
pin 4 = i0; pin 5 = i1; pin 6 = i2; pin 8 = i3; pin 9 = i4; pin 10 = i5;
pin 11 = i6; pin 12 = i7; pin 15 = i8; pin 16 = i9; pin 17 = i10; pin 18 = i11;
pin = !y0;
pinnode = n0;
n0 = i0 & i1 & i2 & i3 # i4 & i5 & i6 & i7 # i8 & i9 & i10 & i11;
y0.d = !n0;
y0.ck = clk;
""",
}


def python_expr(expr):
    """the equation in Python; an XOR ($) only between parenthesised operands"""
    return (expr.replace('!', ' not ').replace('&', ' and ').replace('#', ' or ')
            .replace('$', ' != ').strip())


class Design:
    """the equations of a design: nodes, combinational and registered outputs"""

    def __init__(self, text):
        self.device = re.search(r'Device (\w+);', text).group(1)
        self.pins = {n: p for p, _, n in re.findall(r'pin (\d*) ?= (!?)(\w+);', text)}
        self.active_low = {n for _, low, n in re.findall(r'pin (\d*) ?= (!?)(\w+);', text) if low}
        self.inputs = [n for n in self.pins if n.startswith('i')]
        self.eqs = {}
        self.order = []
        for m in re.finditer(r'^(\w+)(\.\w+)? = (.*);$', text, re.M):
            if m.group(1) == 'pinnode':
                continue
            key = (m.group(1), m.group(2) or '')
            self.eqs[key] = compile(python_expr(m.group(3)), key[0], 'eval')
            self.order.append(key)
        self.regs = [n for n, ext in self.order if ext == '.d']
        self.combs = [n for n, ext in self.order if ext == '' and n.startswith('y')]

    def value(self, key, env):
        return bool(eval(self.eqs[key], {}, env))

    def environment(self, inputs, state):
        env = dict(inputs, **state)
        for name, ext in self.order:
            if ext == '' and name.startswith('n'):
                env[name] = self.value((name, ext), env)
        return env

    def expected(self, vectors):
        """output levels after each vector (and its clock, if any)"""
        state = {r: False for r in self.regs}
        rows = []
        for vec in vectors:
            env = self.environment(vec, state)
            state = {r: (not ((r, '.ar') in self.eqs and self.value((r, '.ar'), env))
                         and self.value((r, '.d'), env)) for r in self.regs}
            env = self.environment(vec, state)
            row = {}
            for y in self.regs + self.combs:
                level = state[y] if y in state else self.value((y, ''), env)
                if (y, '.oe') in self.eqs and not self.value((y, '.oe'), env):
                    row[y] = 'Z'
                else:
                    row[y] = 'H' if level != (y in self.active_low) else 'L'
            rows.append(row)
        return rows


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    checks = 0
    with tempfile.TemporaryDirectory(prefix='fit150x-complement-') as tmp:
        root = Path(tmp)
        for name, text in DESIGNS.items():
            design = Design(text)
            if len(design.inputs) <= 10 and not design.regs:
                vectors = [dict(zip(design.inputs, bits)) for bits in
                           itertools.product((False, True), repeat=len(design.inputs))]
            else:
                rng = random.Random(name)
                vectors = [{n: rng.random() < 0.5 for n in design.inputs} for _ in range(1024)]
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
                    commands.append(f'clock P{pins["clk"]}' if design.regs else 'step')
                r = subprocess.run([str(bindir / ('jedsim' + suffix)), '--no-names',
                                    '-d', design.device, '-u', str(library), 't.jed'],
                                   cwd=work, input='\n'.join(commands) + '\nquit\n',
                                   capture_output=True, text=True, timeout=300)
                rows = [dict(kv.split('=') for kv in line.split('| out:')[1].split())
                        for line in r.stdout.splitlines() if '| out:' in line]
                assert r.returncode == 0 and len(rows) == len(vectors), (name, mode, r.stderr)
                for vec, want, got in zip(vectors, expected, rows):
                    for y, level in want.items():
                        assert got.get(f'P{pins[y]}') == level, (
                            name, mode, y, {n: int(v) for n, v in vec.items()}, level,
                            got.get(f'P{pins[y]}'))
                checks += 1
    print(f'PASS: {checks} fuse maps match their design equations')


if __name__ == '__main__':
    main()
