#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The ATF150x fitter fits designs with wide complements in bounded time.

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
at 1, with a warning.

The design 'together' has e0 = !(a0 & b0 # ... # a9 & b9) and e1, the
same with b shifted by one: the complement of each takes 1024 terms, small
enough alone but not both together. Beside them are the registered 20-bit
comparator q1 and two registers that must take the other polarity to
power up at 0: !q2.d = a0 & b1 (one product) and !q3.d = a1 & b2 # a2 & b3
(a sum). The fitter then takes the complement of each function alone. q1,
whose complement is too large, must not be multiplied out either (2^20
terms again; that kept fit1508 busy for many minutes too) and powers up
at 1, with a warning; q2 and q3 must take their complements and power up
at 0.

The design 'node' (ATF1504) has the node s, a sum of six products of six
inputs each, registered in f (f.d = s) and read by g = s $ c. Multiplying
out the complement of s, 6^6 terms, kept fit1504 busy for many minutes
before it was bounded as well.

Each fit must finish within TIME_LIMIT seconds, and jedsim steps the fuse
map with random inputs and with inputs on which each function changes,
each single bit flipped (clocked into the registers): every output pin
must be its function, and each register must power up at the level the
fitter says.

    fit150x_wide_complement.py BIN_DIR
"""
import os
from pathlib import Path
import random
import re
import signal
import subprocess
import sys
import tempfile
import time

TIME_LIMIT = 60
BITS = 20
SUMS = 10       # the products of e0 and e1 in 'together'
NODE = 6        # 'node': s has NODE products of NODE inputs


def header(device):
    return ('Name cmp; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\n'
            f'Device {device};\n')


def xors(pairs):
    return '\n  # '.join(f'(a{i} $ b{j})' for i, j in pairs)


def flips(base, names):
    """base and the inputs with each single bit of base flipped"""
    out = [dict(base)]
    for name in names:
        v = dict(base)
        v[name] ^= 1
        out.append(v)
    return out


def comparator_design(form):
    names = [f'{x}{i}' for i in range(BITS) for x in 'ab']
    pins = ''.join(f'pin = {n};\n' for n in names)
    same = [(i, i) for i in range(BITS)]
    d = {'device': 'f1508ispplcc84', 'inputs': names, 'outputs': ['eq'], 'clocked': False,
         'warn': [], 'powerup': {}}
    if form == 'together':
        regs = ['q1', 'q2', 'q3']
        body = (''.join(f'pin = e{k};\n' for k in range(2)) + 'pin = clk;\n'
                + ''.join(f'pin = {r};\n{r}.ck = clk;\n' for r in regs))
        for k in range(2):
            body += f'e{k} = !(' + '\n  # '.join(f'a{i} & b{(i + k) % SUMS}' for i in range(SUMS)) + ');\n'
        body += 'q1.d = !(' + xors(same) + ');\n'
        body += '!q2.d = a0 & b1;\n!q3.d = a1 & b2 # a2 & b3;\n'
        d.update(outputs=['e0', 'e1'] + regs, clocked=True, warn=['q1'],
                 powerup={'q1': 'H', 'q2': 'L', 'q3': 'L'})
    elif form == 'registered':
        body = 'pin = eq;\npin = clk;\neq.ck = clk;\neq.d = !(' + xors(same) + ');\n'
        d.update(clocked=True, warn=['eq'], powerup={'eq': 'H'})
    elif form == 'or':
        body = 'pin = eq;\neq = !(' + xors(same) + ');\n'
    elif form == 'and':
        body = 'pin = eq;\neq = ' + '\n  & '.join(f'!(a{i} $ b{i})' for i in range(BITS)) + ';\n'
    else:
        body = 'pin = eq;\n!eq = ' + xors(same) + ';\n'
    d['pld'] = header(d['device']) + pins + body

    def expected(v):
        a = [v[f'a{i}'] for i in range(BITS)]
        b = [v[f'b{i}'] for i in range(BITS)]
        equal = all(a[i] == b[i] for i in range(BITS))
        if form != 'together':
            return {'eq': equal}
        return {'e0': not any(a[i] and b[i] for i in range(SUMS)),
                'e1': not any(a[i] and b[(i + 1) % SUMS] for i in range(SUMS)),
                'q1': equal,
                'q2': not (a[0] and b[1]),
                'q3': not ((a[1] and b[2]) or (a[2] and b[3]))}
    d['expected'] = expected

    # random inputs, and inputs on which the comparators are equal (and e0
    # and e1 of 'together' are 1), also with each single bit flipped
    rng = random.Random(BITS)
    vecs = [{n: rng.randint(0, 1) for n in names} for _ in range(200)]
    for kind in ['equal', 'sums'] if form == 'together' else ['equal']:
        for _ in range(3):
            a = [rng.randint(0, 1) for _ in range(BITS)]
            b = list(a)
            if kind == 'sums':
                for i in range(SUMS):
                    b[i] = int(not a[i] and not a[(i - 1) % SUMS] and rng.randint(0, 1))
            base = {}
            for i in range(BITS):
                base[f'a{i}'], base[f'b{i}'] = a[i], b[i]
            vecs += flips(base, names)
    d['vectors'] = vecs
    return d


def node_design():
    names = [f'i{k}' for k in range(NODE * NODE)] + ['c']
    products = [names[p * NODE:(p + 1) * NODE] for p in range(NODE)]
    d = {'device': 'f1504ispplcc84', 'inputs': names, 'outputs': ['f', 'g'], 'clocked': True,
         'warn': [], 'powerup': {'f': 'L'}}
    d['pld'] = (header(d['device']) + ''.join(f'pin = {n};\n' for n in names)
                + 'pin = clk;\npin = f;\npin = g;\nnode s;\nf.ck = clk;\n'
                + 's = ' + '\n  # '.join(' & '.join(p) for p in products) + ';\n'
                + 'f.d = s;\ng = s $ c;\n')

    def expected(v):
        s = any(all(v[n] for n in p) for p in products)
        return {'f': s, 'g': s != bool(v['c'])}
    d['expected'] = expected

    # random inputs, and inputs on which one product is 1, each bit flipped
    rng = random.Random(NODE)
    vecs = [{n: rng.randint(0, 1) for n in names} for _ in range(200)]
    for p in products:
        base = {n: 0 for n in names}
        base.update({n: 1 for n in p})
        base['c'] = rng.randint(0, 1)
        vecs += flips(base, names)
    d['vectors'] = vecs
    return d


def run_bounded(cmd, cwd, env):
    """run cmd for at most TIME_LIMIT seconds; None when it took longer (it
    is stopped together with the fitter it started)"""
    if os.name == 'nt':
        group = {'creationflags': subprocess.CREATE_NEW_PROCESS_GROUP}
    else:
        group = {'start_new_session': True}
    with subprocess.Popen(cmd, cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          text=True, **group) as p:
        try:
            out, err = p.communicate(timeout=TIME_LIMIT)
        except subprocess.TimeoutExpired:
            if os.name == 'nt':
                subprocess.run(['taskkill', '/F', '/T', '/PID', str(p.pid)], capture_output=True)
            else:
                os.killpg(p.pid, signal.SIGKILL)
            p.communicate()
            return None
    return p.returncode, out + err


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    designs = [(form, comparator_design(form)) for form in ('or', 'and', 'not', 'registered', 'together')]
    designs.append(('node', node_design()))
    checks = 0
    with tempfile.TemporaryDirectory(prefix='fit150x-wide-complement-') as tmp:
        for form, d in designs:
            for mode in ('legacy', 'extended'):
                work = Path(tmp) / f'{form}-{mode}'
                work.mkdir()
                (work / 'cmp.pld').write_text(d['pld'])
                env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent), FUSECRAFT_FIT150X_MODE=mode)
                env.pop('LIBCUPL', None)
                env.pop('FUSECRAFT_PLA_XOR', None)
                start = time.monotonic()
                result = run_bounded([str(bindir / ('cupl' + suffix)), '-j', '-u', str(library), 'cmp.pld'],
                                     work, env)
                if result is None:
                    sys.exit(f'FAIL: design {form} ({mode} mode) still running after {TIME_LIMIT} s')
                seconds = time.monotonic() - start
                returncode, out = result
                assert returncode == 0 and 'Design fits successfully' in out, (form, mode, out[-3000:])
                warned = sorted(set(re.findall(r'Register (\w+) powers up at 1', out)))
                assert warned == d['warn'], (form, mode, warned, out[-3000:])
                pins = {}
                for m in re.finditer(r'^(\w+)\s*:\s*(\d+)\s*$', (work / 'cmp.pin').read_text(), re.M):
                    pins[m.group(1)] = m.group(2)
                clocked = d['clocked']
                missing = [n for n in d['inputs'] + d['outputs'] + (['clk'] if clocked else []) if n not in pins]
                assert not missing, (form, mode, 'pins not in cmp.pin', missing)
                # the first step, before any clock, shows the levels the
                # registers power up with
                commands = ['step'] if clocked else []
                for v in d['vectors']:
                    commands.append('set ' + ' '.join(f'P{pins[n]}={v[n]}' for n in d['inputs']))
                    commands.append(f'clock P{pins["clk"]}' if clocked else 'step')
                r = subprocess.run([str(bindir / ('jedsim' + suffix)), '--no-names', '-d', d['device'],
                                    '-u', str(library), 'cmp.jed'],
                                   cwd=work, input='\n'.join(commands) + '\nquit\n', capture_output=True,
                                   text=True, timeout=300)
                rows = [dict(kv.split('=') for kv in line.split('| out:')[1].split())
                        for line in r.stdout.splitlines() if '| out:' in line]
                assert r.returncode == 0 and len(rows) == len(d['vectors']) + clocked, \
                    (form, mode, r.stderr[-2000:])
                if clocked:
                    first = rows.pop(0)
                    levels = {name: first.get(f'P{pins[name]}') for name in d['powerup']}
                    assert levels == d['powerup'], (form, mode, 'power-up levels', levels)
                wrong = {}
                for v, got in zip(d['vectors'], rows):
                    for name, level in d['expected'](v).items():
                        if got.get(f'P{pins[name]}') != ('H' if level else 'L'):
                            wrong[name] = wrong.get(name, 0) + 1
                assert not wrong, (form, mode, wrong, 'of', len(d['vectors']), 'vectors wrong')
                print(f'design {form} ({mode} mode): fitted in {seconds:.1f} s, '
                      f'{len(d["vectors"])} vectors match on {", ".join(d["outputs"])}')
                checks += 1
    print(f'PASS: {checks} fits')


if __name__ == '__main__':
    main()
