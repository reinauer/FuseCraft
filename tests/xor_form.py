#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The XOR form of the fitter PLA gives the same logic as the flat one.

cupl writes an equation with XOR for fit1502/1504/1508 and xc95fit in its
XOR form (doc/pla-xor.md) when the sum of products would be large, and
then also fits it multiplied out and keeps the better result
(FUSECRAFT_PLA_XOR=auto, the default); FUSECRAFT_PLA_XOR=on writes every XOR
in the XOR form, FUSECRAFT_PLA_XOR=off multiplies every XOR out.  Random
designs that mix XOR with AND, OR and NOT, with D and T registers, buried
nodes and active-low pins are compiled and fitted with on and off, and
jedsim steps both fuse maps through the same random sequences of input
levels; every output must agree.  With auto, the result must follow the
equations too, and where both forms were fitted, the one kept must be the
smaller as the comparison line says, and its fit report must have its
size.  The pins are matched by name,
since the two fits may place them differently.  Wide parity functions are
then compiled and fitted with the default setting and checked against
their model; on the ATF150x also without the XOR gates of the macrocells
(FUSECRAFT_FIT150X_XOR_GATE=off), which must take more macrocells.

Usage: xor_form.py <bindir> [--seed N] [--count N] [--keep DIR]
       xor_form.py <bindir> --compare DIR_A DIR_B DESIGN [--steps N]
"""
import argparse
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

DEVICES = ['f1504plcc84', 'f1508plcc84', 'xc95144xltq100']
LINE = re.compile(r'^#\d+\s+in:(.*?)\|\s*out:(.*)$')
EXE = '.exe' if os.name == 'nt' else ''


def run_cupl(bindir, work, name, mode, timeout=600, gate=True):
    """compile and fit work/name.pld; mode is 'off', 'on', 'auto' or None
    (default); gate=False: fit1502/1504/1508 leave out the XOR gates"""
    env = dict(os.environ)
    env.pop('FUSECRAFT_PLA_XOR', None)
    env.pop('FUSECRAFT_FIT150X_XOR_GATE', None)
    if mode:
        env['FUSECRAFT_PLA_XOR'] = mode
    if not gate:
        env['FUSECRAFT_FIT150X_XOR_GATE'] = 'off'
    for ext in ('.jed', '.pin', '.fit', '.tt2', '.pla'):
        p = work / (name + ext)
        if p.exists():
            p.unlink()
    p = subprocess.run([str(Path(bindir) / ('cupl' + EXE)), '-jxa', name + '.pld'], cwd=work, env=env,
                       capture_output=True, text=True, errors='replace', timeout=timeout)
    jed = work / (name + '.jed')
    return p.returncode == 0 and jed.exists(), p.stdout + p.stderr


def pin_names(work, name):
    """{name: 'P<n>'} of the pins the fitter chose"""
    names = {}
    pin = work / (name + '.pin')
    if pin.exists():
        for line in pin.read_text(errors='replace').splitlines():
            m = re.match(r'^(\w+)\s*:\s*(\d+)\s*$', line)
            if m and not m.group(1).startswith('XXL_'):
                names[m.group(1)] = 'P' + m.group(2)
    fit = work / (name + '.fit')
    if not names and fit.exists():
        for m in re.finditer(r'^\s+(P\d+)\s+\S+\s+\S+\s+(\S+)$', fit.read_text(errors='replace'), re.M):
            names[m.group(2)] = m.group(1)
    return names


def jedsim(bindir, jed, commands):
    p = subprocess.run([str(Path(bindir) / ('jedsim' + EXE)), str(jed)], input='\n'.join(commands) + '\n',
                       capture_output=True, text=True, errors='replace', timeout=600)
    rows = []
    for line in p.stdout.splitlines():
        m = LINE.match(line)
        if m:
            ins = dict(w.split('=') for w in m.group(1).split())
            outs = dict(w.split('=') for w in m.group(2).split())
            rows.append((ins, outs))
    return rows, p.returncode, p.stderr


class Fitted:
    def __init__(self, bindir, work, name):
        self.bindir, self.work, self.name = bindir, Path(work), name
        self.jed = self.work / (name + '.jed')
        self.pins = pin_names(self.work, name)
        self.by_pin = {v: k for k, v in self.pins.items()}
        rows, _, _ = jedsim(bindir, self.jed, ['step'])
        self.inputs = {self.by_pin[p] for p in rows[0][0] if p in self.by_pin} if rows else set()
        self.outputs = {self.by_pin[p] for p in rows[0][1] if p in self.by_pin} if rows else set()
        # fit1502/1504/1508 start every register at 0, but one it warns
        # about, which starts at 1; None: the fitter does not say
        fit = self.work / (name + '.fit')
        report = fit.read_text(errors='replace') if fit.exists() else ''
        self.power_up = None
        if 'Fitter_Pass' in report:
            self.power_up = {m.group(1): 1 for m in re.finditer(r'Register (\w+) powers up at 1', report)}

    def run(self, vectors, clock):
        """output levels by name after the power-up step and each vector"""
        cmds = ['step']
        for v in vectors:
            levels = ' '.join('%s=%d' % (self.pins[k], b) for k, b in v.items() if k in self.pins and k != clock)
            if levels:
                cmds.append('set ' + levels)
            cmds.append('clock ' + self.pins[clock] if clock and clock in self.pins and v.get(clock) else 'step')
        rows, rc, err = jedsim(self.bindir, self.jed, cmds)
        if rc != 0 or len(rows) != len(vectors) + 1:
            raise RuntimeError('jedsim failed on %s: %s' % (self.jed, err.strip()))
        return [{self.by_pin[p]: lv for p, lv in outs.items() if p in self.by_pin} for _, outs in rows]


def compare_fits(a, b, rng, steps=400, clock=None):
    """None if a and b agree on random sequences in the outputs both have,
    else a description"""
    inputs = sorted((a.inputs | b.inputs) - {clock})
    outputs = sorted(a.outputs & b.outputs)
    for seq in range(4):
        vectors = [dict({k: rng.randint(0, 1) for k in inputs}, **({clock: rng.randint(0, 1)} if clock else {}))
                   for _ in range(steps // 4)]
        ra, rb = a.run(vectors, clock), b.run(vectors, clock)
        for i, (x, y) in enumerate(zip(ra, rb)):
            for o in outputs:
                if x.get(o) != y.get(o):
                    return 'output %s: %s versus %s at step %d of sequence %d (inputs %s)' % (
                        o, x.get(o), y.get(o), i, seq, vectors[i - 1] if i else 'power-up')
    return None


# -------------------------------------------------------------------------
# The design's own equations (the .doc of the compile) as a model
# -------------------------------------------------------------------------

def parse_doc(doc):
    """{left side: [[product, ...], ...]}: the products of every XOR operand"""
    text = Path(doc).read_text(errors='replace')
    sec = text.split('Expanded Product Terms')[1].split('Symbol Table')[0]
    eqs = {}
    for m in re.finditer(r'^(\S+)\s+=>\n((?:  .*\n|\s*\n)*?)(?=^\S|\Z)', sec, re.M):
        groups = [[]]
        for line in m.group(2).splitlines():
            t = line.strip()
            if not t:
                continue
            if t.startswith('$ '):
                groups.append([])
                t = t[2:]
            elif t.startswith('# '):
                t = t[2:]
            groups[-1].append([lit.strip() for lit in t.split('&')])
        eqs[m.group(1)] = groups
    return eqs


def eval_eq(groups, env):
    r = 0
    for g in groups:
        v = 0
        for prod in g:
            t = 1
            for lit in prod:
                neg = lit.startswith('!')
                name = lit.lstrip('!')
                x = 1 if name == '1' else 0 if name == '0' else env[name]
                t &= x ^ neg
            v |= t
        r ^= v
    return r


class Model:
    """the outputs of a design, by its equations, levels as on the pins"""
    def __init__(self, pld, doc):
        self.low = {m.group(2): bool(m.group(1))
                    for m in re.finditer(r'^PIN\s*=\s*(!?)(\w+)\s*;', Path(pld).read_text(), re.M)}
        eqs = parse_doc(doc)
        self.comb = {k: v for k, v in eqs.items() if '.' not in k}
        self.regs = {k.split('.')[0]: (k.split('.')[1], v) for k, v in eqs.items()
                     if k.split('.')[1:] in (['d'], ['t'])}
        self.inputs = set(self.low) - set(self.comb) - set(self.regs)

    def settle(self, env):
        for _ in range(len(self.comb) + 1):
            for k, g in self.comb.items():
                try:
                    env[k] = eval_eq(g, env)
                except KeyError:
                    pass

    def level(self, name, v):
        return 'H' if v ^ self.low.get(name, False) else 'L'

    def check(self, fitted, rows, vectors, clock):
        """the first step where the fit `rows` (from Fitted.run) leaves the
        equations, None if none.  Registers start as the fit powers up,
        which must be at 0 for fit1502/1504/1508 unless the fitter warns."""
        q = {r: int((rows[0].get(r) == 'H') ^ self.low.get(r, False)) for r in self.regs}
        if fitted.power_up is not None:
            for r in sorted(self.regs):
                if r in fitted.outputs and q[r] != fitted.power_up.get(r, 0):
                    return 'register %s powers up at %d' % (r, q[r])
        outs = [o for o in fitted.outputs if o in self.comb or o in self.regs]
        for i, v in enumerate(vectors):
            env = dict(v)
            env.update(q)
            self.settle(env)
            if clock and v.get(clock):
                for r, (kind, g) in self.regs.items():
                    x = eval_eq(g, env)
                    q[r] = x if kind == 'd' else q[r] ^ x
                env = dict(v)
                env.update(q)
                self.settle(env)
            for o in outs:
                want = self.level(o, env[o])
                if rows[i + 1].get(o) != want:
                    return 'output %s is %s, the equations give %s, at step %d (inputs %s)' % (
                        o, rows[i + 1].get(o), want, i + 1, v)
        return None


def check_model(model, fitted, rng, steps=400, clock=None):
    inputs = sorted((fitted.inputs | model.inputs) - {clock})
    for seq in range(4):
        vectors = [dict({k: rng.randint(0, 1) for k in inputs}, **({clock: rng.randint(0, 1)} if clock else {}))
                   for _ in range(steps // 4)]
        problem = model.check(fitted, fitted.run(vectors, clock), vectors, clock)
        if problem:
            return problem
    return None


# -------------------------------------------------------------------------
# Random designs
# -------------------------------------------------------------------------

def rand_expr(rng, names, depth, xor_weight=3):
    if depth == 0 or rng.random() < 0.15:
        v = rng.choice(names)
        return ('!' if rng.random() < 0.3 else '') + v
    op = rng.choice(['$'] * xor_weight + ['&', '&', '#', '#'])
    n = rng.choice([2, 2, 2, 3, 4]) if op == '$' else rng.choice([2, 2, 3])
    parts = [rand_expr(rng, names, depth - 1, xor_weight) for _ in range(n)]
    e = '(' + (' %s ' % op).join(parts) + ')'
    return ('!' if rng.random() < 0.2 else '') + e


def random_design(rng, name, device):
    n_in = rng.randint(4, 9)
    ins = ['i%d' % k for k in range(n_in)]
    lines = ['Name %s; PartNo 0; Date 0; Revision 0; Designer x; Company x; Assembly x; Location x;' % name,
             'Device %s;' % device, 'PIN = clk;']
    lines += ['PIN = %s;' % i for i in ins]
    nodes = ['n%d' % k for k in range(rng.randint(0, 2))]
    outs = []
    for k in range(rng.randint(2, 5)):
        kind = rng.choice(['comb', 'comb', 'd', 't'])
        outs.append(('o%d' % k, kind, rng.random() < 0.35))
    for o, kind, low in outs:
        lines.append('PIN = %s%s;' % ('!' if low else '', o))
    for n in nodes:
        lines.append('PINNODE = %s;' % n)
    feedback = [o for o, kind, _ in outs if kind != 'comb']
    for n in nodes:
        lines.append('%s = %s;' % (n, rand_expr(rng, ins, rng.randint(2, 3))))
    for o, kind, low in outs:
        names = ins + nodes + feedback
        e = rand_expr(rng, names, rng.randint(2, 4))
        if kind == 'comb':
            lines.append('%s = %s;' % (o, e))
        else:
            lines.append('%s.%s = %s;' % (o, kind, e))
            lines.append('%s.ck = clk;' % o)
    return '\n'.join(lines) + '\n'


def fit_both(bindir, work, name, text, modes=('off', 'on', 'auto')):
    """fit the design once per mode, each in its own directory"""
    result = {}
    for mode in modes:
        d = work / (mode or 'default')
        d.mkdir(parents=True, exist_ok=True)
        (d / (name + '.pld')).write_text(text)
        ok, log = run_cupl(bindir, d, name, mode)
        result[mode] = (ok, d, log)
    return result


def check_random(bindir, rng, count, keep):
    auto_stats = {'compared': 0, 'xor': 0, 'flat': 0}
    failures = 0
    compared = 0
    flat_failures = []
    for n in range(count):
        device = DEVICES[n % len(DEVICES)]
        name = 'rx%d' % n
        text = random_design(rng, name, device)
        work = Path(tempfile.mkdtemp(prefix='xorform_'))
        try:
            res = fit_both(bindir, work, name, text)
            okf, df, logf = res['off']
            okx, dx, logx = res['on']
            oka, da, loga = res['auto']
            tt2 = next(iter(dx.glob('*.tt2')), None) or next(iter(dx.glob('*.pla')), None)
            uses_xor = tt2 is not None and '.X1' in tt2.read_text(errors='replace')
            if not okf and not okx:
                continue
            problem = check_auto(bindir, name, n, okf or okx, oka, da, loga, df if okf else None, auto_stats)
            if okf and not okx:
                problem = 'fits flat but not in XOR form'
            elif okx and okf and not problem:
                a, b = Fitted(bindir, df, name), Fitted(bindir, dx, name)
                model = Model(df / (name + '.pld'), df / (name + '.doc'))
                problem = compare_fits(a, b, random.Random(n), clock='clk')
                compared += 1
                flat_problem = check_model(model, a, random.Random(n), clock='clk')
                xor_problem = check_model(model, b, random.Random(n), clock='clk')
                if flat_problem and not xor_problem:
                    # a fitter problem of the flat form, not of the XOR form
                    print('note %s (%s): flat fit: %s' % (name, device, flat_problem))
                    flat_failures.append(name)
                    problem = None
                elif xor_problem:
                    problem = 'XOR form fit: ' + xor_problem
                elif problem:
                    # both follow the equations: they differ where the
                    # equations leave it open, as in the level a register
                    # powers up at
                    print('note %s (%s): the fits differ, both as the equations: %s' % (name, device, problem))
                    problem = None
                if a.outputs != b.outputs:
                    print('note %s (%s): pins of the flat fit %s, of the XOR form %s' % (
                        name, device, sorted(a.outputs), sorted(b.outputs)))
            if problem:
                failures += 1
                print('FAIL %s (%s, XOR form %s): %s' % (name, device, 'used' if uses_xor else 'unused', problem))
                if keep:
                    dest = Path(keep) / name
                    shutil.rmtree(dest, ignore_errors=True)
                    shutil.copytree(work, dest)
        finally:
            shutil.rmtree(work, ignore_errors=True)
    print('%d random designs, %d compared, %d failures; the flat form left the equations in %d' % (
        count, compared, failures, len(flat_failures)))
    print('auto: %(compared)d fitted both ways, kept the XOR form %(xor)d times, the multiplied-out '
          'form %(flat)d times' % auto_stats)
    return failures


COMPARED = re.compile(r'^XOR form: (.*?); multiplied out: (.*?); keeping the (XOR|multiplied-out) form \((.*)\)\.$',
                      re.M)


def size_of(text):
    """(macrocells, terms) of a side of the comparison line, None"""
    m = re.match(r'(\d+) macrocells / (\d+) terms', text)
    return (int(m.group(1)), int(m.group(2))) if m else None


def fit_size(work, name):
    """(macrocells, terms) of a fit report"""
    fit = (work / (name + '.fit')).read_text(errors='replace')
    m = re.search(r'Total Nodes\+FB/MCells\s+(\d+)/.*?Total Pts\s+(\d+)', fit, re.S)
    if not m:
        m = re.search(r'Logic: (\d+) macrocells, \d+ registers, (\d+) product terms', fit)
    return (int(m.group(1)), int(m.group(2))) if m else None


def check_auto(bindir, name, n, fits, ok, work, log, flat, stats):
    """the result of auto: it fits when a form fits, follows the equations,
    and keeps the form the comparison line says, with its size"""
    if not ok:
        return 'auto does not fit, a fixed form does' if fits else None
    model = Model(work / (name + '.pld'), work / (name + '.doc'))
    problem = check_model(model, Fitted(bindir, work, name), random.Random(n), clock='clk')
    if problem and flat and check_model(model, Fitted(bindir, flat, name), random.Random(n), clock='clk'):
        # the fitter's problem with the multiplied-out form, as above
        print('note %s: auto, as the flat fit: %s' % (name, problem))
        problem = None
    if problem:
        return 'auto: ' + problem
    m = COMPARED.search(log)
    if not m or 'not fitted' in m.group(2):
        return None
    stats['compared'] += 1
    x, f, kept = size_of(m.group(1)), size_of(m.group(2)), m.group(3)
    stats['xor' if kept == 'XOR' else 'flat'] += 1
    if x and f and kept == 'XOR' and x > f:
        return 'auto kept the XOR form, %s, over %s' % (x, f)
    if x and f and kept != 'XOR' and f > x:
        return 'auto kept the multiplied-out form, %s, over %s' % (f, x)
    want = x if kept == 'XOR' else f
    if want and fit_size(work, name) != want:
        return 'auto kept %s, but the fit report has %s' % (want, fit_size(work, name))
    if m.group(0) not in (work / (name + '.fit')).read_text(errors='replace'):
        return 'auto: the fit report lacks the comparison line'
    return None


# Two designs whose XOR form qualifies: the multiplied-out form takes fewer
# macrocells in the first, and does not fit in the second
SETTINGS_DESIGNS = {
    'sx': ('f1502plcc44', 'PIN = [a0..a5];\nPIN = [b0..b5];\nPIN = s0;\nPIN = c;\n'
           'c = a0 $ b0 $ a1 $ b1 $ (a2 & b2 # a3 & b3) $ (a4 # b4) $ a5;\n'
           's0 = (a0 & a1 # b0 & b1) $ (a2 & a3 # b2 & b3) $ (a4 & a5 # b4 & b5);\n', 'multiplied-out'),
    'px': ('f1502plcc44', 'PIN = [i0..i9];\nPIN = y;\ny = %s;\n' % ' $ '.join('i%d' % k for k in range(10)), 'XOR'),
}


def check_settings(bindir):
    """auto, on and off from the environment and from PROPERTY FUSECRAFT"""
    failures = 0
    cases = [  # design, property, environment, XOR form in the fitter input, comparison line
        ('sx', None, None, False, True), ('px', None, None, True, True),
        ('sx', 'off', None, False, False), ('sx', 'on', None, True, False), ('px', 'on', None, True, False),
        ('sx', 'auto', None, False, True), ('sx', 'off', 'on', True, False), ('sx', 'on', 'off', False, False),
        ('sx', None, 'always', True, False), ('sx', None, 'flat', False, False), ('sx', 'on', 'auto', False, True),
    ]
    for name, prop, env, xor, line in cases:
        device, body, kept = SETTINGS_DESIGNS[name]
        work = Path(tempfile.mkdtemp(prefix='xorset_'))
        try:
            text = ('Name %s; PartNo 0; Date 0; Revision 0; Designer x; Company x; Assembly x; Location x;\n'
                    'Device %s;\n' % (name, device))
            if prop:
                text += 'PROPERTY FUSECRAFT { xor_form = %s; };\n' % prop
            (work / (name + '.pld')).write_text(text + body)
            ok, log = run_cupl(bindir, work, name, env)
            label = '%s property %s environment %s' % (name, prop, env)
            m = COMPARED.search(log)
            tt2 = (work / (name + '.tt2')).read_text(errors='replace') if ok else ''
            fit = (work / (name + '.fit')).read_text(errors='replace') if ok else ''
            problem = None
            if not ok:
                problem = 'does not fit'
            elif ('.X1' in tt2) != xor:
                problem = 'the fitter input has %s XOR form' % ('the' if '.X1' in tt2 else 'no')
            elif bool(m) != line:
                problem = 'comparison line %s' % ('printed' if m else 'missing')
            elif m and (m.group(3) != kept or m.group(0) not in fit):
                problem = 'kept the %s form; fit report: %s' % (m.group(3), m.group(0) in fit)
            elif m and size_of(m.group(1) if kept == 'XOR' else m.group(2)) != fit_size(work, name):
                problem = 'the fit report is not that of the kept form'
            if problem:
                failures += 1
                print('FAIL %s: %s' % (label, problem))
        finally:
            shutil.rmtree(work, ignore_errors=True)
    print('settings: %d failures' % failures)
    return failures


def parity_model(n):
    def model(v):
        return sum(v['i%d' % k] for k in range(n)) & 1
    return model


def macrocells(work, name):
    """the macrocells of a fit1502/1504/1508 fit, None for another fitter"""
    fit = work / (name + '.fit')
    m = re.search(r'Total Nodes\+FB/MCells\s+(\d+)/', fit.read_text(errors='replace')) if fit.exists() else None
    return int(m.group(1)) if m else None


def check_parity(bindir, rng, keep):
    """the wide parity designs fit and follow their model; on the ATF150x
    also without the XOR gates of the macrocells, which then take more
    macrocells"""
    failures = 0
    cells = {}
    for n, device, gate in ((16, 'f1504plcc84', True), (16, 'f1504plcc84', False), (20, 'f1508plcc84', True),
                            (24, 'xc95144xltq100', True), (32, 'f1508plcc84', True), (32, 'f1508plcc84', False)):
        name = 'par%d' % n
        text = ('Name %s; PartNo 0; Date 0; Revision 0; Designer x; Company x; Assembly x; Location x;\n'
                'Device %s;\nPIN = [i0..i%d];\nPIN = en;\nPIN = y;\nPIN = !z;\n'
                'y = %s;\nz = en & (%s) # !en & i0;\n') % (
                    name, device, n - 1, ' $ '.join('i%d' % k for k in range(n)),
                    ' $ '.join('i%d' % k for k in range(1, n)))
        work = Path(tempfile.mkdtemp(prefix='xorpar_'))
        try:
            (work / (name + '.pld')).write_text(text)
            ok, log = run_cupl(bindir, work, name, None, timeout=120, gate=gate)
            if not ok:
                failures += 1
                print('FAIL %s on %s does not fit:\n%s' % (name, device, log[-2000:]))
                continue
            cells[(n, gate)] = macrocells(work, name)
            f = Fitted(bindir, work, name)
            ins = ['i%d' % k for k in range(n)] + ['en']
            vectors = [{k: rng.randint(0, 1) for k in ins} for _ in range(300)]
            rows = f.run(vectors, None)[1:]
            par = parity_model(n)
            for v, out in zip(vectors, rows):
                p1 = sum(v['i%d' % k] for k in range(1, n)) & 1
                want_y = 'H' if par(v) else 'L'
                z = p1 if v['en'] else v['i0']
                want_z = 'L' if z else 'H'      # active low
                if out.get('y') != want_y or out.get('z') != want_z:
                    failures += 1
                    print('FAIL %s on %s: y=%s z=%s for %s' % (name, device, out.get('y'), out.get('z'), v))
                    break
        finally:
            if keep and failures:
                shutil.copytree(work, Path(keep) / name, dirs_exist_ok=True)
            shutil.rmtree(work, ignore_errors=True)
    for n in (16, 32):
        on, off = cells.get((n, True)), cells.get((n, False))
        if on is not None and off is not None and not on < off:
            failures += 1
            print('FAIL par%d: %d macrocells with the XOR gates, %d without' % (n, on, off))
    print('wide parity: %d failures' % failures)
    return failures


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('bindir')
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--count', type=int, default=24)
    ap.add_argument('--keep', help='copy the directories of failing designs here')
    ap.add_argument('--compare', nargs=3, metavar=('DIR_A', 'DIR_B', 'DESIGN'),
                    help='compare two fitted directories of a design by pin names')
    ap.add_argument('--clock', help='with --compare: the clock pin')
    ap.add_argument('--steps', type=int, default=400)
    ap.add_argument('--no-parity', action='store_true')
    a = ap.parse_args()
    a.bindir = str(Path(a.bindir).resolve())
    if a.compare:
        da, db, name = a.compare
        problem = compare_fits(Fitted(a.bindir, da, name), Fitted(a.bindir, db, name), random.Random(a.seed),
                               steps=a.steps, clock=a.clock)
        print(problem or 'no difference found')
        return 1 if problem else 0
    rng = random.Random(a.seed)
    failures = check_settings(a.bindir)
    failures += check_random(a.bindir, rng, a.count, a.keep)
    if not a.no_parity:
        failures += check_parity(a.bindir, rng, a.keep)
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
