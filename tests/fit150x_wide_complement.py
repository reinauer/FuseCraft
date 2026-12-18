#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The ATF150x fitter fits a wide comparator in bounded time.

eq = !((a0 $ b0) # ... # (a19 $ b19)) is the complement of a sum of one
term per differing bit: cupl writes those 40 terms of !eq (as it does for
the hand-written !eq = (a0 $ b0) # ...). The fitter complements every
function to see whether the other polarity takes fewer terms; the
complement here is the comparator itself, 2^20 terms, and working it out
kept fit1508 busy for many minutes. The complement is now given up past a
bound and such a function keeps its polarity.

The comparator is compiled through cupl and fit1508 in legacy and in
extended mode, written in three ways, and registered (eq.d = ...): a
register powers up at 0 and so would take the polarity of 2^20 terms;
the fitter must fit it in the polarity of 40 terms instead, powering up
at 1, with a warning. Each fit must finish within TIME_LIMIT seconds, and jedsim steps
the fuse map with random inputs and with equal inputs with each single
bit flipped (clocked into the register): the pin eq must be the
comparator.

    fit150x_wide_complement.py BIN_DIR
"""
import os
from pathlib import Path
import random
import re
import subprocess
import sys
import tempfile
import time

TIME_LIMIT = 60
BITS = 20
HEADER = ('Name cmp; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\n'
          'Device f1508ispplcc84;\n')


def comparator(form):
    pins = ''.join(f'pin = a{i};\npin = b{i};\n' for i in range(BITS)) + 'pin = eq;\n'
    if form == 'registered':
        return (HEADER + pins + 'pin = clk;\neq.ck = clk;\neq.d = !('
                + '\n  # '.join(f'(a{i} $ b{i})' for i in range(BITS)) + ');\n')
    if form == 'or':
        body = 'eq = !(' + '\n  # '.join(f'(a{i} $ b{i})' for i in range(BITS)) + ');\n'
    elif form == 'and':
        body = 'eq = ' + '\n  & '.join(f'!(a{i} $ b{i})' for i in range(BITS)) + ';\n'
    else:
        body = '!eq = ' + '\n  # '.join(f'(a{i} $ b{i})' for i in range(BITS)) + ';\n'
    return HEADER + pins + body


def vectors():
    rng = random.Random(BITS)
    out = [[rng.randint(0, 1) for _ in range(2 * BITS)] for _ in range(200)]
    for _ in range(3):
        a = [rng.randint(0, 1) for _ in range(BITS)]
        base = [x for v in a for x in (v, v)]
        out.append(base)
        for k in range(2 * BITS):
            flipped = list(base)
            flipped[k] ^= 1
            out.append(flipped)
    return out


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    library = bindir.parent / 'share/lincupl/lincupl.dl'
    names = [f'{x}{i}' for i in range(BITS) for x in 'ab']
    vecs = vectors()
    checks = 0
    with tempfile.TemporaryDirectory(prefix='fit150x-wide-complement-') as tmp:
        for form in ('or', 'and', 'not', 'registered'):
            for mode in ('legacy', 'extended'):
                work = Path(tmp) / f'{form}-{mode}'
                work.mkdir()
                (work / 'cmp.pld').write_text(comparator(form))
                env = dict(os.environ, LINCUPL_SHARE=str(library.parent), LINCUPL_FIT150X_MODE=mode)
                env.pop('LIBCUPL', None)
                env.pop('LINCUPL_PLA_XOR', None)
                start = time.monotonic()
                try:
                    p = subprocess.run([str(bindir / ('cupl' + suffix)), '-j', '-u', str(library), 'cmp.pld'],
                                       cwd=work, env=env, capture_output=True, text=True, timeout=TIME_LIMIT)
                except subprocess.TimeoutExpired:
                    sys.exit(f'FAIL: {BITS}-bit comparator ({form} form, {mode} mode) still running after '
                             f'{TIME_LIMIT} s')
                seconds = time.monotonic() - start
                out = p.stdout + p.stderr
                assert p.returncode == 0 and 'Design fits successfully' in out, (form, mode, out[-3000:])
                warned = 'Register eq powers up at 1' in out
                assert warned == (form == 'registered'), (form, mode, out[-3000:])
                pins = {}
                for m in re.finditer(r'^(\w+)\s*:\s*(\d+)\s*$', (work / 'cmp.pin').read_text(), re.M):
                    pins[m.group(1)] = m.group(2)
                clocked = form == 'registered'
                missing = [n for n in names + ['eq'] + (['clk'] if clocked else []) if n not in pins]
                assert not missing, (form, mode, 'pins not in cmp.pin', missing)
                commands = []
                for v in vecs:
                    commands.append('set ' + ' '.join(f'P{pins[names[k]]}={v[k]}' for k in range(2 * BITS)))
                    commands.append(f'clock P{pins["clk"]}' if clocked else 'step')
                r = subprocess.run([str(bindir / ('jedsim' + suffix)), '--no-names', '-d', 'f1508ispplcc84',
                                    '-u', str(library), 'cmp.jed'],
                                   cwd=work, input='\n'.join(commands) + '\nquit\n', capture_output=True,
                                   text=True, timeout=300)
                rows = [dict(kv.split('=') for kv in line.split('| out:')[1].split())
                        for line in r.stdout.splitlines() if '| out:' in line]
                assert r.returncode == 0 and len(rows) == len(vecs), (form, mode, r.stderr[-2000:])
                wrong = 0
                for v, got in zip(vecs, rows):
                    want = 'H' if all(v[2 * i] == v[2 * i + 1] for i in range(BITS)) else 'L'
                    wrong += got.get(f'P{pins["eq"]}') != want
                assert wrong == 0, (form, mode, wrong, 'of', len(vecs), 'vectors wrong')
                print(f'{BITS}-bit comparator ({form} form, {mode} mode): fitted in {seconds:.1f} s, '
                      f'{len(vecs)} vectors match')
                checks += 1
    print(f'PASS: {checks} fits')


if __name__ == '__main__':
    main()
