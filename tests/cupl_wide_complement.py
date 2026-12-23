#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""cupl writes a wide comparator for a fitter as its complement.

eq = !((a0 $ b0) # ... # (aN $ bN)) and eq = !(a0 $ b0) & ... & !(aN $ bN)
are the AND of one XNOR per bit: 2^n product terms multiplied out, a
million for 20 bits, which cupl used to work on for hours.  The
complement has 2n.  For a device that a fitter implements, cupl
multiplies out the complement of an equation that would take more than
4096 products, as if the design said !eq = (a0 $ b0) # ...: the PLA names
the output "eq-" and the macrocell inverts it.  Elsewhere it gives an
equation up when one AND would make more than 65535 products.

For 20 and 28 bits on the EPM7128S (max7fit) and the XC95144XL (xc95fit),
cupl must write the PLA (-b, no fitter) within COMPILE_SECONDS, with the 2n
terms of the complement; the design is then fitted (-j), and the fitted
map, stepped by jedsim, must be the comparator: for random inputs, and
for random equal inputs with each single bit flipped. On the XC95144XL the
40 terms of !eq for 20 bits fit a function block's inputs but not one
macrocell's terms: xc95fit moves the terms of a few bits into one node
and must take at most XC95_CELLS macrocells (it took 13 by expanding the
function around single inputs). A device that cupl fuses itself
(ATV2500) cannot take the complement and must stop within COMPILE_SECONDS
with [0030cb].

Usage: cupl_wide_complement.py <bindir>
"""
import os
from pathlib import Path
import random
import re
import subprocess
import sys
import tempfile
import time

HEADER = 'Name cmp; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\nDevice %s;\n'
COMPILE_SECONDS = 10
XC95_CELLS = 3
CASES = [('epm7128splcc84', 'pof'), ('xc95144xltq100', 'jed')]


def comparator(device, bits, form):
    pins = ''.join(f'pin = a{i};\npin = b{i};\n' for i in range(bits)) + 'pin = eq;\n'
    if form == 'or':
        body = 'eq = !(' + '\n  # '.join(f'(a{i} $ b{i})' for i in range(bits)) + ');\n'
    else:
        body = 'eq = ' + '\n  & '.join(f'!(a{i} $ b{i})' for i in range(bits)) + ';\n'
    return HEADER % device + pins + body


def exe(bindir, name):
    return str(bindir / (name + ('.exe' if os.name == 'nt' else '')))


def compile_design(bindir, library, work, source, env, flag):
    (work / 'cmp.pld').write_text(source)
    start = time.monotonic()
    p = subprocess.run([exe(bindir, 'cupl'), flag, '-u', str(library), 'cmp.pld'], cwd=work, env=env,
                       capture_output=True, text=True, timeout=120)
    return p, time.monotonic() - start


def pin_map(report):
    """design signal -> pin number from the max7fit or xc95fit report"""
    pins = {}
    for m in re.finditer(r'^(\w+)\s+(\d+)\s+(?:LC\d+|input)', report, re.M):
        pins[m.group(1)] = int(m.group(2))
    for m in re.finditer(r'^\s+P(\d+)\s+\S+\s+(?:input|output)\s+(\w+)', report, re.M):
        pins[m.group(2)] = int(m.group(1))
    return pins


def vectors(bits, rng):
    out = [[rng.randint(0, 1) for _ in range(2 * bits)] for _ in range(200)]
    for _ in range(3):
        a = [rng.randint(0, 1) for _ in range(bits)]
        base = [x for v in a for x in (v, v)]
        out.append(base)
        for k in range(2 * bits):
            flipped = list(base)
            flipped[k] ^= 1
            out.append(flipped)
    return out


def check_map(bindir, library, work, image, bits, env):
    pins = pin_map((work / 'cmp.fit').read_text())
    names = [f'{x}{i}' for i in range(bits) for x in 'ab']
    missing = [s for s in names + ['eq'] if s not in pins]
    assert not missing, ('pins not in the fit report', missing)
    vecs = vectors(bits, random.Random(bits))
    commands = []
    for v in vecs:
        commands.append('set ' + ' '.join(f'P{pins[names[k]]}={v[k]}' for k in range(2 * bits)))
        commands.append('step')
    p = subprocess.run([exe(bindir, 'jedsim'), '-u', str(library), image], input='\n'.join(commands) + '\nquit\n',
                       cwd=work, env=env, capture_output=True, text=True, timeout=300)
    levels = re.findall(rf'\| out:.*?\bP{pins["eq"]}=([HL01XZ])', p.stdout)
    assert len(levels) == len(vecs), (len(levels), len(vecs), p.stdout[-2000:], p.stderr[-2000:])
    wrong = 0
    for v, level in zip(vecs, levels):
        want = 'H1' if all(v[2 * i] == v[2 * i + 1] for i in range(bits)) else 'L0'
        if level not in want:
            wrong += 1
    assert wrong == 0, (image, wrong, 'of', len(vecs), 'vectors wrong')
    return len(vecs)


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    env.pop('FUSECRAFT_PLA_XOR', None)
    with tempfile.TemporaryDirectory(prefix='wide-complement-') as temp:
        for device, image in CASES:
            for bits in (20, 28):
                for form in ('or', 'and'):
                    work = Path(temp) / f'{device}-{bits}-{form}'
                    work.mkdir()
                    source = comparator(device, bits, form)
                    p, seconds = compile_design(bindir, library, work, source, env, '-b')
                    out = p.stdout + p.stderr
                    assert p.returncode == 0, (device, bits, form, out[-3000:])
                    assert seconds < COMPILE_SECONDS, (device, bits, form, f'{seconds:.1f} s', out[-3000:])
                    pla = (work / 'cmp.pla').read_text()
                    assert re.search(r'^\.ob\s+eq-\s*$', pla, re.M), (device, bits, form, pla[:2000])
                    terms = int(re.search(r'^\.p\s+(\d+)', pla, re.M).group(1))
                    assert terms == 2 * bits, (device, bits, form, terms)
                    p, fit_seconds = compile_design(bindir, library, work, source, env, '-j')
                    out = p.stdout + p.stderr
                    assert p.returncode == 0, (device, bits, form, out[-3000:])
                    if image == 'jed':
                        cells = int(re.search(r'(\d+) macrocells, \d+ product terms', out).group(1))
                        assert cells <= XC95_CELLS, (device, bits, form, cells, 'macrocells')
                    count = check_map(bindir, library, work, str(work / f'cmp.{image}'), bits, env)
                    print(f'{device}: {bits}-bit comparator ({form} form): PLA in {seconds:.1f} s, '
                          f'{terms} terms of !eq; fitted in {fit_seconds:.1f} s, {count} vectors match')
        # a device without a fitter cannot take the complement
        work = Path(temp) / 'v2500'
        work.mkdir()
        lanes = 17
        signals = [f'a{i}' for i in range(lanes)] + [f'b{i}' for i in range(lanes)] + ['ready']
        numbers = [n for n in range(1, 40) if n != 20]
        source = HEADER % 'v2500' + ''.join(f'pin {n} = {s};\n' for s, n in zip(signals, numbers))
        source += 'ready = ' + '\n  & '.join(f'(a{i} # b{i})' for i in range(lanes)) + ';\n'
        p, seconds = compile_design(bindir, library, work, source, env, '-j')
        out = p.stdout + p.stderr
        assert p.returncode != 0 and '[0030cb] expression too large to multiply out:  ready' in out, out[-3000:]
        assert seconds < COMPILE_SECONDS, (f'{seconds:.1f} s', out[-3000:])
        print(f'v2500: {lanes} lanes reported as too large in {seconds:.1f} s')
    print('PASS: cupl_wide_complement')
    return 0


if __name__ == '__main__':
    sys.exit(main())
