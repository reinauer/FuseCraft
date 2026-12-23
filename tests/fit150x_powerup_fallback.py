#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The ATF150x fitters: registers given the polarity with fewer product
terms when a design does not fit otherwise.

A register normally takes the polarity of its power-up level, so that it
powers up 0 as the design says (see fit150x_powerup.py).  When the design
does not fit that way, the fitter tries again with the registers whose
complement has fewer product terms in that polarity, as few of them as it
needs, those that save the most terms first.  Each of them then powers up
at 1, and the fitter names it in a warning.

The design here has 16 registered outputs on an ATF1502, each the
complement of three products of four inputs: 9 product terms or more in
the polarity of its power-up level, 3 in the other.  It does not fit with
every register at its power-up level.  The fitter must fit it, warn about
some but not all of the registers, and jedsim must show from power-up,
without a clock or a reset, exactly the named registers at 1.  After a reset
every register is 0, and clocked with a series of inputs every output
follows its function.

With 5 more outputs the design needs more I/O pins than the device has.  It
does not fit either way; the fitter must say so, end with the exit status
of a design that does not fit, and leave the report of the first attempt,
without warnings about registers.

    fit150x_powerup_fallback.py BIN_DIR
"""
import os
from pathlib import Path
import random
import re
import subprocess
import sys
import tempfile

DEVICE = 'f1502plcc44'
INPUTS = ['a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'g2', 'h2']

# qN.d = !(<products>)
PRODUCTS = [
    '!c & j & !b & !e # d & !b & h & a # l & !h & !e & !d',
    'k & i & a & g # !g2 & !h & !h2 & !i # e & !a & g & i',
    'e & b & l & f # !i & k & !d & e # !g & j & !a & !h',
    '!i & l & !k & !f # h2 & !g & !f & h # j & !h2 & !g2 & !g',
    '!d & !i & g2 & !h2 # e & !k & i & j # l & !i & c & !g2',
    'f & !j & i & !d # a & !i & g2 & j # !k & !c & i & j',
    '!e & !a & !k & b # !d & !e & !b & !j # c & !k & !e & !g2',
    '!a & !e & !g & f # i & !d & !j & !g # l & c & !h & i',
    '!g2 & l & !i & h # !f & !k & g2 & g # e & !b & !g2 & h2',
    'c & !a & i & !g2 # h2 & !g2 & !l & !j # !k & g & !j & d',
    'a & !f & !j & !g # !j & !g2 & !c & !f # !i & f & !k & h2',
    'b & !c & g2 & l # !h2 & !e & f & l # l & !h & !c & !j',
    '!h2 & g2 & c & !l # !j & !i & d & h2 # b & h & !e & h2',
    '!b & g & h2 & !a # !h & c & !k & d # !g2 & !i & !e & h2',
    'a & !h2 & !g2 & !e # !b & !f & j & h # !i & !l & !h & !k',
    'f & !b & e & g2 # !d & !g & e & a # e & d & f & !b',
]
REGS = [f'q{n}' for n in range(len(PRODUCTS))]
WARNING = re.compile(r'^Warning: Register (\w+) powers up at 1, not 0\b.*reset', re.M)


def design(extra_outputs=0):
    lines = ['Name t; Device %s;' % DEVICE,
             'pin 43 = clk; pin 1 = r; pin 2 = g2; pin 44 = h2;',
             'pin = [a,b,c,d,e,f,g,h,i,j,k,l];']
    for q, p in zip(REGS, PRODUCTS):
        lines.append(f'pin = {q}; {q}.d = !({p}); {q}.ck = clk; {q}.ar = r;')
    for n in range(extra_outputs):
        lines.append(f'pin = x{n}; x{n}.d = {INPUTS[n]}; x{n}.ck = clk;')
    return '\n'.join(lines) + '\n'


def value(products, inputs):
    """the function !(products) for the inputs (name: 0/1)"""
    def literal(lit):
        lit = lit.strip()
        return 1 - inputs[lit[1:]] if lit.startswith('!') else inputs[lit]
    return 0 if any(all(literal(x) for x in p.split('&')) for p in products.split('#')) else 1


def fit(bindir, library, work, mode, text):
    suffix = '.exe' if os.name == 'nt' else ''
    work.mkdir()
    (work / 't.pld').write_text(text)
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent), FUSECRAFT_FIT150X_MODE=mode)
    for v in ('LIBCUPL', 'FUSECRAFT_FIT150X_FEWER_TERMS', 'FUSECRAFT_FIT150X_PROBE'):
        env.pop(v, None)
    return subprocess.run([str(bindir / ('cupl' + suffix)), '-j', '-u', str(library), 't.pld'],
                          cwd=work, env=env, capture_output=True, text=True, timeout=120)


def check_fallback(bindir, library, work, mode):
    p = fit(bindir, library, work, mode, design())
    out = p.stdout + p.stderr
    assert p.returncode == 0 and 'Design fits successfully' in out, (mode, out)
    assert 'Trying the polarity with fewer product terms for up to 16 registers' in out, (mode, out)
    warned = WARNING.findall(out)
    report = (work / 't.fit').read_text()
    assert WARNING.findall(report) == warned, (mode, 'report', report)
    assert warned and len(set(warned)) == len(warned) and set(warned) < set(REGS), (mode, warned)

    pins = {}
    for m in re.finditer(r'^(\w+)\s*:\s*(\d+)\s*$', (work / 't.pin').read_text(), re.M):
        if int(m.group(2)) < 600:
            pins[m.group(1)] = m.group(2)

    def drive(values, reset=0):
        return 'set ' + ' '.join(f'P{pins[n]}={values.get(n, 0)}' for n in INPUTS) + \
            f' P{pins["r"]}={reset} P{pins["clk"]}=0'
    rnd = random.Random(150)
    vectors = [{n: rnd.randint(0, 1) for n in INPUTS} for _ in range(12)]
    commands = [drive({}), 'step', drive({}, 1), 'step', drive({})]
    expected = [{q: 'H' if q in warned else 'L' for q in REGS}, {q: 'L' for q in REGS}]
    for v in vectors:
        commands += [drive(v), f'clock P{pins["clk"]}']
        expected.append({q: 'H' if value(p, v) else 'L' for q, p in zip(REGS, PRODUCTS)})
    suffix = '.exe' if os.name == 'nt' else ''
    r = subprocess.run([str(bindir / ('jedsim' + suffix)), '--no-names', '-d', DEVICE,
                        '-u', str(library), 't.jed'], cwd=work,
                       input='\n'.join(commands) + '\nquit\n', capture_output=True, text=True,
                       timeout=120)
    rows = [dict(kv.split('=', 1) for kv in line.split('| out:')[1].split())
            for line in r.stdout.splitlines() if '| out:' in line]
    assert r.returncode == 0 and len(rows) == len(expected), (mode, r.stdout, r.stderr)
    for step, (want, got) in enumerate(zip(expected, rows)):
        what = ('power-up', 'reset')[step] if step < 2 else f'after clock {step - 1}'
        for q, level in want.items():
            assert got.get(f'P{pins[q]}') == level, (mode, what, q, level, got.get(f'P{pins[q]}'))
    return len(warned)


def check_no_fit(bindir, library, work, mode):
    p = fit(bindir, library, work, mode, design(extra_outputs=5))
    out = p.stdout + p.stderr
    assert p.returncode != 0 and 'Design fits successfully' not in out, (mode, out)
    assert 'Trying the polarity with fewer product terms' in out, (mode, out)
    assert 'Design does not fit with that polarity either' in out, (mode, out)
    assert not WARNING.search(out), (mode, out)
    report = (work / 't.fit').read_text()
    assert not WARNING.search(report) and not (work / 't.jed').exists(), (mode, report)


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    with tempfile.TemporaryDirectory(prefix='fit150x-powerup-fallback-') as tmp:
        for mode in ('legacy', 'extended'):
            n = check_fallback(bindir, library, Path(tmp) / f'fits-{mode}', mode)
            check_no_fit(bindir, library, Path(tmp) / f'nofit-{mode}', mode)
            print(f'{mode}: {n} of {len(REGS)} registers power up at 1, as the warnings say')
    print('PASS: the polarity with fewer product terms is used only as far as needed')


if __name__ == '__main__':
    main()
