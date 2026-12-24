#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""max7fit fits designs on the EPM7512AE and EPM7512B, and jedsim replays
each POF against the design's equations.

Every package jedsim reads is fitted: the EPM7512AE in TQFP144, PQFP208
and FineLine BGA 256, the EPM7512B in TQFP144, Ultra FineLine BGA 169,
PQFP208 and FineLine BGA 256, and the BGA 256 of both where the
reader has it. cupl writes the PLA of each design for an
EPM7128S (the pins the test locks go into its pin list), max7fit -p fits
it for the part, and jedsim steps the POF with random inputs and clock
pulses on the pins of the fit report. A model of the design in this
file, which reads the same equations, gives every output (Z where its
enable is off) after every step. The report gives MAX+PLUS II's delays.

The designs: outputs on nearly every pin of the package; ten outputs,
each with an enable of its own, which take all ten global enables (the
last four picked by the pad's extra enable bit); a ring of 48 registers
on the first global clock with the global clear, eight of them on pins
of the LABs past Z; sums wider than a cell (parallel expanders), single
terms read by several sums (shared expanders), an XOR, a T register with
a clock enable, a register with a product-term clock and clear and one
with a preset; and outputs on the four pins of the JTAG port, which
max7fit refuses while the port is on and fits with it off. An eleventh
enable does not fit, and the report names the LABs AA to AF.

Usage: max7fit_512.py <bindir>
"""
import random
import re
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

PARTS = ['EPM7512AETC144-7', 'EPM7512AEQC208-10', 'EPM7512AEFC256-12', 'EPM7512BTC144-5',
         'EPM7512BUC169-7', 'EPM7512BQC208-10', 'EPM7512BFC256-5']
# the BGA 256, fitted where the reader knows it
BGA = ['EPM7512AEBC256-7', 'EPM7512BBC256-10']
# TDI, TMS, TCK, TDO of each package, from MAX+PLUS II fits (BGA pins
# count balls in row order from A1, 20 to a row on the BGA 256: A2, B12,
# V12, Y2)
JTAG = {'TC144': (4, 20, 89, 104), 'QC208': (176, 127, 30, 189), 'FC256': (52, 134, 139, 61),
        'UC169': (56, 108, 114, 62), 'BC256': (2, 32, 352, 382)}

# tPD of one product term from an I/O pin, as MAX+PLUS II's timing
# netlists give it
TPD = {'EPM7512AETC144-7': '7.5', 'EPM7512AEQC208-10': '10.0', 'EPM7512AEFC256-12': '12.0',
       'EPM7512BTC144-5': '5.5', 'EPM7512BUC169-7': '7.5', 'EPM7512BQC208-10': '10.0', 'EPM7512BFC256-5': '5.5',
       'EPM7512AEBC256-7': '7.5', 'EPM7512BBC256-10': '10.0'}

HEAD = ('Name {name}; Partno none; Date 12/16/26; Revision 01; Designer FuseCraft; Company FuseCraft;\n'
        'Assembly none; Location none;\nDevice epm7128splcc84;\n')

# A design: its inputs (a leading ! marks an active-low pin), outputs,
# buried nodes and equations, in the CUPL this file also evaluates.
# Registers are clocked by "clk" unless they name a clock.
ENABLES = dict(ins=[f'd{i}' for i in range(10)] + [f'e{i}' for i in range(10)],
               outs=[f'y{i}' for i in range(10)],
               eqs=[f'y{i} = d{i};\ny{i}.oe = e{i};' for i in range(10)])
RING = dict(ins=['clk', '!clr'] + [f'a{i}' for i in range(8)], outs=[f'q{i}' for i in range(48)],
            eqs=[f'q{i}.d = q{(i + 47) % 48} $ (a{i % 8} & q{(i + 16) % 48});' for i in range(48)] +
                ['[q0..47].ck = clk;', '[q0..47].ar = clr;'])
MIX = dict(ins=['clk', 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h'], outs=['w', 'x', 't', 'p', 's', 'z', 'v'],
           nodes=['n1', 'n2'],
           eqs=['n1 = a & b & !c;', 'n2 = !(d & e);',
                'w = n1 # n2 & f # a & d # b & e # c & f # g & h # a & !h # !b & g # d & !f # !e & h;',
                'x = (a & b # c & !d) $ (e & f);',
                'z = n1 & h # !n2 & g # n1 & !f;',
                'v = !n1 & n2 # a & e & !h;',
                't.t = a & b;', 't.ck = clk;', 't.ce = c;',
                'p.d = d # e;', 'p.ck = f & g;', 'p.ar = h & a & b;',
                's.d = s # a & d;', 's.ck = clk;', 's.ap = b & c & e;'])


def pads(n):
    """outputs on n pins, nearly every pin of the package: they reach the
    LABs past Z"""
    return dict(ins=['a', 'b'], outs=[f'o{i}' for i in range(n)],
                eqs=[f'o{i} = {"a" if i % 3 == 0 else "!b" if i % 3 == 1 else "a & b"};' for i in range(n)])


# the outputs of pads() on each package: its I/O pins less the JTAG port
# and a few more
OUTPUTS = {'TC144': 108, 'UC169': 129, 'QC208': 164, 'FC256': 200, 'BC256': 200}
# outputs on the pins of the JTAG port, which it frees
FREE = dict(ins=['a', 'b'], outs=['y', 'z', 'u', 'v'],
            eqs=['y = a & b;', 'z = a # b;', 'u = a $ b;', 'v = !a;'])

checks = 0


def run(bindir, args, cwd, code=0):
    p = subprocess.run([str(bindir / args[0]), *map(str, args[1:])], cwd=cwd,
                       capture_output=True, text=True, timeout=900)
    out = p.stdout + p.stderr
    if code is not None:
        assert p.returncode == code, (args, p.returncode, out)
    return out


def source(name, d, extra=''):
    """the design in CUPL"""
    lines = [HEAD.format(name=name), extra]
    lines += [f'pin = {n};' for n in d['ins'] + d['outs']]
    lines += [f'pinnode = {n};' for n in d.get('nodes', [])]
    lines += d['eqs']
    return '\n'.join(lines) + '\n'


# ---- the model ----

def parse(text):
    toks = re.findall(r'[A-Za-z_]\w*|[()!&#$]', text)
    pos = [0]

    def peek():
        return toks[pos[0]] if pos[0] < len(toks) else None

    def take():
        pos[0] += 1
        return toks[pos[0] - 1]

    def atom():
        t = take()
        if t == '!':
            return ('not', atom())
        if t == '(':
            v = expr()
            assert take() == ')'
            return v
        return ('var', t)

    def binary(op, sub):
        def f():
            v = sub()
            while peek() == op:
                take()
                v = (op, v, sub())
            return v
        return f
    expr = binary('#', binary('$', binary('&', atom)))
    tree = expr()
    assert pos[0] == len(toks), text
    return tree


def value(tree, env):
    op = tree[0]
    if op == 'var':
        return env[tree[1]]
    if op == 'not':
        return 1 - value(tree[1], env)
    a, b = value(tree[1], env), value(tree[2], env)
    return a & b if op == '&' else a | b if op == '#' else a ^ b


class Model:
    """the design's equations: combinational nodes and outputs, D and T
    registers that load on the rising edge of their clock (the pin clk or
    a product term), with a clock enable, an asynchronous clear and
    preset; registers start at 0"""

    def __init__(self, d):
        self.low = {n[1:] for n in d['ins'] if n.startswith('!')}
        self.ins = [n.lstrip('!') for n in d['ins']]
        self.outs = d['outs']
        self.comb, self.regs, self.oe = {}, {}, {}
        text = '\n'.join(d['eqs'])
        for m in re.finditer(r'\[(\w+?)(\d+)\.\.(\d+)\]\.(\w+)\s*=\s*([^;]*);', text):
            for i in range(int(m.group(2)), int(m.group(3)) + 1):
                text += f'\n{m.group(1)}{i}.{m.group(4)} = {m.group(5)};'
        for m in re.finditer(r'(?m)^\s*(\w+)(?:\.(\w+))?\s*=\s*([^;]*);', text):
            n, ext, e = m.group(1), m.group(2), parse(m.group(3))
            if ext is None:
                self.comb[n] = e
            elif ext == 'oe':
                self.oe[n] = e
            else:
                self.regs.setdefault(n, {})[ext] = e
        for n, r in self.regs.items():
            r.setdefault('ck', ('var', 'clk'))
        self.state = {n: 0 for n in self.regs}
        self.clocks = None

    def env(self, pins):
        env = {n: (1 - pins[n] if n in self.low else pins[n]) for n in self.ins}
        env.update(self.state)
        for _ in range(4):
            for n, e in self.comb.items():
                env[n] = value(e, env)
        return env

    def step(self, pins):
        env = self.env(pins)
        clocks = {n: value(r['ck'], env) for n, r in self.regs.items()}
        if self.clocks is not None:
            load = {}
            for n, r in self.regs.items():
                if clocks[n] and not self.clocks[n] and value(r.get('ce', ('var', '1')), {**env, '1': 1}):
                    load[n] = value(r['d'], env) if 'd' in r else self.state[n] ^ value(r['t'], env)
            self.state.update(load)
        self.clocks = clocks
        env = self.env(pins)
        for n, r in self.regs.items():
            if 'ar' in r and value(r['ar'], env):
                self.state[n] = 0
            elif 'ap' in r and value(r['ap'], env):
                self.state[n] = 1
        env = self.env(pins)
        out = {}
        for o in self.outs:
            v = env[o]
            out[o] = 'Z' if o in self.oe and not value(self.oe[o], env) else 'HL'[1 - v]
        return out


def replay(bindir, pof, d, pins, steps, seed):
    """step the POF with jedsim and the model with the same inputs"""
    global checks
    model = Model(d)
    rnd = random.Random(seed)
    ins = model.ins
    clocks = [n for n in ins if n == 'clk']
    data = [n for n in ins if n not in clocks]
    level = {n: (1 if n in model.low else 0) for n in ins}
    cmds, want = [], []
    for k in range(steps):
        if clocks and k % 3 == 2:
            for c in clocks:
                for v in (1, 0):
                    level[c] = v
                    cmds.append(f'set P{pins[c]}={v}; step')
                    want.append(model.step(dict(level)))
            continue
        for n in data:
            if n in model.low:
                level[n] = int(rnd.random() < 0.9)
            elif rnd.random() < 0.4:
                level[n] = rnd.randint(0, 1)
        cmds.append(' '.join(f'set P{pins[n]}={level[n]};' for n in data) + ' step')
        want.append(model.step(dict(level)))
    script = '\n'.join(c.replace('; ', '\n') for c in cmds) + '\nquit\n'
    p = subprocess.run([str(bindir / 'jedsim'), str(pof)], input=script, capture_output=True, text=True,
                       timeout=900)
    assert p.returncode == 0, p.stdout + p.stderr
    shown = [line for line in p.stdout.splitlines() if ' out: ' in line]
    assert len(shown) == len(want), (len(shown), len(want), p.stdout[-2000:])
    for k, (line, w) in enumerate(zip(shown, want)):
        got = dict(re.findall(r'P(\d+)=([HLZX])', line.split(' out: ')[1]))
        for o, v in w.items():
            assert got.get(str(pins[o])) == v, (pof, k, o, pins[o], v, line)
    checks += 1
    return len(want)


def report_pins(fit):
    pins = {}
    for line in fit.splitlines():
        m = re.match(r'(\S+)\s+(\d+)\s+(LC\d+|input)', line)
        if m:
            pins[m.group(1)] = int(m.group(2))
    return pins


def fit(bindir, work, name, d, part, pins=None, extra='', code=0):
    """cupl writes the PLA, max7fit fits it for part: the report"""
    w = work / f'{name}-{part}'
    w.mkdir()
    (w / f'{name}.pld').write_text(source(name, d, extra))
    run(bindir, ['cupl', '-jx', f'{name}.pld'], w, code=None)
    pla = w / f'{name}.pla'
    assert pla.exists(), name
    # the pin numbers of the part, which cupl's device has not got, go
    # into the PLA's pin list
    text = pla.read_text()
    for n, number in (pins or {}).items():
        text, k = re.subn(rf'(?m)^(#\$ PINS .*\b{n}[+-]):0\b', rf'\g<1>:{number}', text)
        assert k == 1, (n, text[:1500])
    pla.write_text(text)
    out = run(bindir, ['max7fit', f'{name}.pla', '-p', part, '-o', f'{name}-{part}.pof'], w, code=code)
    if code:
        return out
    assert f'{part}, ' in out, out
    return w / f'{name}-{part}.pof', (w / f'{name}-{part}.fit').read_text()


def main():
    global checks
    bindir = Path(sys.argv[1]).resolve()
    for tool in ('cupl', 'max7fit', 'jedsim'):
        if not (bindir / tool).exists() and not (bindir / (tool + '.exe')).exists():
            print(f'SKIP: {tool} is not built')
            return 77
    samples = 0
    with tempfile.TemporaryDirectory(prefix='max7fit-512-') as temp:
        work = Path(temp)
        (work / 'probe.pld').write_text(source('probe', FREE))
        run(bindir, ['cupl', '-jx', 'probe.pld'], work, code=None)
        bga = [p for p in BGA if 'is not a MAX 7000 device' not in
               run(bindir, ['max7fit', 'probe.pla', '-p', p, '-o', 'probe.pof'], work, code=None)]
        for part in PARTS + bga:
            pkg = re.search(r'(TC144|QC208|FC256|UC169|BC256)', part).group(1)
            high = []
            for name, d in (('pads', pads(OUTPUTS[pkg])), ('enables', ENABLES), ('ring', RING), ('mix', MIX)):
                # eight registers of the ring on the pins of LABs AA to AF
                lock = {f'q{i * 6}': p for i, p in enumerate(high[:8])} if name == 'ring' else None
                pof, report = fit(bindir, work, name, d, part, lock)
                assert '/512 (' in report and 'epm7512' in report, report
                pins = report_pins(report)
                samples += replay(bindir, pof, d, pins, 60, zlib.crc32((part + name).encode()))
                if name == 'pads':
                    cells = sorted(((int(c), int(p)) for p, c in
                                    re.findall(r'(?m)^o\d+\s+(\d+)\s+LC(\d+)', report)), reverse=True)
                    assert cells[2][0] > 416, report
                    high = [p for c, p in cells[:8]]
                if name == 'enables':
                    assert 'Global enables       10/10' in report, report
                    # a pin through one term to a pin: MAX+PLUS II's tPD
                    grade = part[part.index('-'):]
                    assert (f"Timing (the MAX 7000 data sheet model, MAX+PLUS II's delays) at speed grade {grade}"
                            in report), report
                    assert re.search(rf'(?m)^tPD +{TPD[part]} ns ', report), report
                    checks += 2
                if name == 'ring':
                    assert 'Global clear         used' in report and 'GCLK1 used' in report, report
                    labs = re.findall(r'(?m)^([A-Z]{1,2})\s+(\d+)\s+\d+/36', report)
                    assert [n for n, _ in labs][-6:] == ['AA', 'AB', 'AC', 'AD', 'AE', 'AF'], report
                    assert any(c != '0' for n, c in labs if len(n) == 2), report
                    checks += 1
                if name == 'mix':
                    assert 'shared expander in LAB' in report and ', terms of LC' in report, report
                    checks += 1
            # the JTAG port off: the design's outputs on its pins
            tdi, tms, tck, tdo = JTAG[pkg]
            free = {'y': tdi, 'z': tms, 'u': tck, 'v': tdo}
            out = fit(bindir, work, 'held', FREE, part, free, code=1)
            assert 'belongs to the JTAG port' in out, out
            pof, report = fit(bindir, work, 'free', FREE, part, free, 'property altera { jtag = off; };')
            assert 'JTAG port off' in report, report
            samples += replay(bindir, pof, FREE, report_pins(report), 20, 7)
            checks += 2
        # an eleventh enable
        d = dict(ins=ENABLES['ins'] + ['d10', 'e10'], outs=ENABLES['outs'] + ['y10'],
                 eqs=ENABLES['eqs'] + ['y10 = d10;\ny10.oe = e10;'])
        out = fit(bindir, work, 'eleven', d, 'EPM7512BFC256-5', code=1)
        assert 'more than ten different output enables' in out, out
        checks += 1
    print(f'PASS: {checks} max7fit EPM7512 checks, {samples} steps replayed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
