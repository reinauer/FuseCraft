#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Designs fitted by xc95fit behave as designed.

cupl compiles each design of tests/xc95fit/fit_*.pld for its XC9500XL
device and starts xc95fit, which writes the fuse map and the fit report.
jedsim steps the fuse map through sequences of pin levels, and every
output level is compared with a model of the design written here:

  fit_count   T flip-flop counter with enable, reset and terminal count,
              a buried counter, an active-low output (XC9572XL)
  fit_wide    the primes below 256 (export chains), a parity, a
              multiplexer (XC95144XL)
  fit_bidir   a bidirectional pin read back, clock enable, preset, an
              output enable from a pin (XC9536XL)
  fit_locks   locked pins on the XC95288XL, kept in the fit report
  fit_gsrgts  one input as reset, preset and output enable in both
              polarities, on one pin (XC95144XL)

fit_wide also runs spread over the function blocks (PROPERTY xilinx
spread = on, and xc95fit -spread), which must use more blocks with fewer
macrocells in each than the packed fit and still behave as designed.

The same PLA files are fitted again for parts of the 5 V XC9500 (xc95fit
-p), where a clock enable becomes logic, clocks and output enables are
inverted on the global nets only and macrocells reach the function blocks
through the interconnect:

  fit_xc95    both edges of one clock, a clock enable, an output enable
              in both polarities, a register read back

and every fit must again behave as designed.

cupl fits a small design for each of its 5 V XC9500 entries (on the
XC9536 it names the PLA file without its extension); the two XC95180
entries are refused, as xc95fit has no device data for that part.

The interconnect of the 5 V XC9500 (designs of tests/xc95fit for the
XC95144, fitted by cupl):

  fit_wand    the AND of forty registers, most of them complemented, more
              than the 36 inputs of a block: a wired AND of the
              interconnect builds the AND of some of them, in place of a
              macrocell (43 macrocells, 44 with -nouim); the -dump of the
              fuse map has the interconnect line with several macrocells,
              and complemented ones drive it inverted (uiminv), also where
              another block reads them alone
  fit_gated   buried nodes with an output enable, which read 1 while it
              is off; with -optimize density the macrocell of the parity
              n drives the interconnect only while its enable is on
              (uimoe=oe), the register r becomes logic
  fit_wreads  (written here) 32 registers that each decode one value of
              21 inputs, and four outputs, each the OR of eight of them,
              on the 36 macrocells of the XC9536: a block that holds two
              outputs would need 21 + 16 inputs, more than its 36, so the
              design fits only with each output reading its registers as
              one wired AND (complemented, on one block input); every
              register is set and cleared through the pins, and with
              -nouim the design does not fit

Then: ten sums of about twenty terms of nine inputs, packed into two
blocks of the XC95144XL: the blocks exchange sums so that no export chain
reaches farther than needed (a PLA written here; every input combination
checked, and the slowest path no slower than 11.4 ns at grade -10); five
sums of 32 terms on the two blocks of the XC9536XL, two in each block
and the fifth split over the room both have left (a PLA written here,
every input combination checked); xc95fit refuses a pin the package does
not have and a pin it leaves unconnected, and a design too large for its
device does not fit (exit 1, which cupl reports).

Last, a design whose sums the mapping has to split again and again: two
7-bit registers, a taking a + b and b taking a while an enable is on (a
PLA written here, the sum bits in XOR form, the carries multiplied out),
on the XC9536XL. The carry of the low bits becomes a node that the high
sum bits read, so the design fits in at most 24 macrocells and 120
product terms and must behave as designed; it did not fit while the
sums were only expanded around single inputs. xc95fit must finish within
45 seconds of processor time (not checked on Windows): every set of
options maps the design anew and splits the same functions, which took
about 90 seconds when each split weighed every input again; it takes 1
to 2 seconds now. Nine bits do not fit the XC9536XL, which xc95fit must
say within 100 seconds of processor time: it maps the design with each
of its nine sets of options, which takes 25 to 30 seconds on a recent
Mac and up to 50 on a busy CI runner, and took about 160 seconds before
the carries became nodes. Processor time grows on a loaded machine too,
so a run over its limit is run once more, and only a second run over
it fails.

Usage: xc95fit_fit.py <bindir>
"""
import itertools
import random
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

try:
    import resource
except ImportError:         # Windows: no processor time of children
    resource = None

ROOT = Path(__file__).resolve().parent
DESIGNS = ROOT / 'xc95fit'
PRIMES = {n for n in range(2, 256) if all(n % d for d in range(2, int(n ** 0.5) + 1))}


class Sim:
    """jedsim on a fuse map: commands collected, run at once"""

    def __init__(self, bindir, work, jed, report):
        self.bindir, self.work, self.jed = bindir, work, jed
        self.commands, self.expect, self.lines = [], [], 0
        # the pins the fitter chose, from the pin list of its report
        self.pin = {m.group(2): m.group(1) for m in
                    re.finditer(r'^\s+(P\d+)\s+\S+\s+\S+\s+(\S+)$', report, re.M)}
        self.name = {v: k for k, v in self.pin.items()}

    def set(self, **levels):
        self.commands.append('set ' + ' '.join('%s=%s' % (self.pin[k], int(v) if isinstance(v, bool) else v)
                                               for k, v in levels.items()))

    def step(self):
        self.commands.append('step')
        self.lines += 1

    def clock(self, pin='clk'):
        self.commands.append('clock ' + self.pin[pin])
        self.lines += 1

    def check(self, what, **levels):
        """the output levels after the last step or clock (each prints a
        line): True/False or 'Z'"""
        self.expect.append((self.lines - 1, what, levels))

    def run(self):
        p = subprocess.run([str(self.bindir / 'jedsim'), self.jed],
                           input='\n'.join(self.commands) + '\n',
                           cwd=self.work, capture_output=True, text=True)
        assert p.returncode == 0, p.stdout + p.stderr
        shows = [line for line in p.stdout.splitlines() if '| out:' in line]
        assert len(shows) == self.lines, (len(shows), self.lines, p.stdout[-2000:])
        for index, what, levels in self.expect:
            line = shows[index]
            got = {self.name.get(k, k): v for k, v in
                   (w.split('=') for w in line.split('| out:')[1].split())}
            for pin, want in levels.items():
                level = want if isinstance(want, str) else 'H' if want else 'L'
                assert got.get(pin) == level, '%s: %s: %s is %s, want %s\n%s' % (
                    self.jed, what, pin, got.get(pin), level, line)
        return len(self.expect)


def count(sim):
    rng = random.Random(1)
    sim.set(rst=1, en=0, clk=0)
    sim.step()
    sim.set(rst=0)
    sim.step()
    q = s = 0
    sim.check('reset', **{'q%d' % i: False for i in range(8)})
    for n in range(300):
        en = rng.random() < 0.8
        sim.set(en=en)
        sim.clock()
        if en:
            q = (q + 1) & 255
        s = (s + 1) & 15
        levels = {'q%d' % i: bool(q >> i & 1) for i in range(8)}
        levels['tc'] = q == 255 and en
        levels['nz'] = s != 15          # active low: low when all of s are 1
        sim.check('clock %d, en %d' % (n, en), **levels)
    sim.set(rst=1)
    sim.step()
    sim.check('reset again', **{'q%d' % i: False for i in range(8)})


def wide(sim):
    for v in range(256):
        sim.set(**{'a%d' % i: v >> i & 1 for i in range(8)}, sel=v & 1)
        sim.step()
        par = bin(v & 63).count('1') & 1
        m = (v >> 6 & 1) if v & 1 else (v >> 7 & 1)
        sim.check('a = %d' % v, prime=v in PRIMES, par=bool(par), m=bool(m))


def bidir(sim):
    rng = random.Random(2)
    sim.set(clk=0, pre=1, ce=0, a=0, b=0, c=0, dir=1, oe=1, t='*')
    sim.step()
    sim.set(pre=0)
    sim.step()
    q = True
    sim.check('preset', q=True)
    for n in range(200):
        a, b, c = (rng.random() < 0.5 for _ in range(3))
        d, ce, oe = (rng.random() < 0.5 for _ in range(3))
        drive = rng.random() < 0.5
        levels = dict(a=a, b=b, c=c, dir=d, ce=ce, oe=oe)
        levels['t'] = '*' if d else int(drive)
        sim.set(**levels)
        sim.clock()
        if ce:
            q = a != c
        pin = (a and b) if d else drive
        want = dict(r=pin and c, q=q, y=(a or b) if oe else 'Z')
        if d:
            want['t'] = a and b
        sim.check('step %d' % n, **want)


def locks(sim):
    for v in range(16):
        a, b, c, d = (bool(v >> i & 1) for i in range(4))
        sim.set(a=a, b=b, c=c, d=d, clk=0)
        sim.clock()
        sim.check('v = %d' % v, x=a and b, y=c or d, z=a != d)


def gsrgts(sim):
    rng = random.Random(5)
    q = s = False
    for n in range(200):
        r, a, b = (rng.random() < 0.5 for _ in range(3))
        r = r or n == 0                 # from reset: no power-up state
        sim.set(clk=0, r=r, a=a, b=b)
        sim.step()
        if r:
            q, s = False, True
        sim.check('r %d, step %d' % (r, n), q=q, s=s, y=(a and b) if r else 'Z', z='Z' if r else (a or b))
        sim.clock()
        if not r:
            q, s = a, b
        sim.check('clock %d' % n, q=q, s=s)


def xc95(sim):
    rng = random.Random(3)
    sim.set(clk=0, a=0, b=0, c=0, en=0, oe=0)
    sim.step()
    q1 = q2 = q3 = False
    for n in range(200):
        a, b, c, en, oe = (rng.random() < 0.5 for _ in range(5))
        sim.set(a=a, b=b, c=c, en=en, oe=oe)
        sim.step()
        sim.set(clk=1)                  # rising edge: q1, q3
        sim.step()
        if en:
            q3 = a != q1
        q1 = a
        sim.check('rise %d' % n, q1=q1, q3=q3, r=q3 and b, y1=b if oe else 'Z', y2='Z' if oe else c)
        a = rng.random() < 0.5
        sim.set(a=a, clk=0)             # falling edge: q2
        sim.step()
        q2 = a
        sim.check('fall %d' % n, q1=q1, q2=q2, q3=q3)


def wand(sim):
    rng = random.Random(5)
    want = [i % 3 == 0 for i in range(40)]

    def check(what, q, d):
        sim.check(what, y=q == want, z=(q[38] and q[1]) or (q[39] and q[0]),
                  w=(not q[37] and d[0]) or (q[36] and not d[1]))

    sim.set(clk=0, ld=1, **{'d%d' % i: int(want[i]) for i in range(40)})
    sim.clock()
    q = list(want)
    check('all set', q, want)
    for n in range(40):
        # one register the other way, then back
        d = list(want)
        d[n] = not d[n]
        sim.set(**{'d%d' % n: int(d[n])})
        sim.clock()
        check('q%d the other way' % n, d, d)
        sim.set(**{'d%d' % n: int(want[n])})
        sim.clock()
        check('q%d back' % n, want, want)
    q = list(want)
    for n in range(100):
        ld = rng.random() < 0.7
        d = [w if rng.random() < 0.97 else not w for w in want]
        sim.set(ld=int(ld), **{'d%d' % i: int(d[i]) for i in range(40)})
        sim.clock()
        if ld:
            q = d
        check('step %d' % n, q, d)


def gated(sim):
    rng = random.Random(6)
    sim.set(clk=0, d=0, re=0, **{'a%d' % i: 0 for i in range(4)}, **{'e%d' % i: 0 for i in range(6)},
            **{'x%d' % i: 0 for i in range(4)})
    sim.step()
    r = False
    for n in range(300):
        a = [rng.random() < 0.5 for _ in range(4)]
        e = [rng.random() < 0.8 for _ in range(6)]
        x = [rng.random() < 0.5 for _ in range(4)]
        dd, re_ = rng.random() < 0.5, rng.random() < 0.5
        sim.set(d=int(dd), re=int(re_), **{'a%d' % i: int(a[i]) for i in range(4)},
                **{'e%d' % i: int(e[i]) for i in range(6)}, **{'x%d' % i: int(x[i]) for i in range(4)})
        sim.clock()
        r = dd
        # off, a node reads 1
        n_ = (sum(a) % 2 == 1) or not all(e)
        r_ = r or not re_
        sim.check('step %d' % n, z=(x[0] if r_ else x[1]), **{'y%d' % i: n_ and x[i] for i in range(4)})


# PLA, model and the XC9500 parts it is fitted to
XC9500_FITS = [('fit_count', count, ['xc9572-pc84', 'xc95108-pc84']),
               ('fit_wide', wide, ['xc95144-tq100', 'xc95288-hq208']),
               ('fit_bidir', bidir, ['xc9536-pc44', 'xc95216-hq208']),
               ('fit_xc95', xc95, ['xc9536-vq44', 'xc9572-pc84', 'xc95144-tq100', 'xc95288-hq208'])]


def adder_pla(n, device):
    """registers a and b of n bits: while en, a takes a + b and b takes a,
    and a reloads 1 when both are 0; the sum bits as XOR operands, the
    carries multiplied out"""
    regs = ['a%d' % i for i in range(n)] + ['b%d' % i for i in range(n)]
    ins = regs + ['clk', 'en', 'rst']
    col = {s: k for k, s in enumerate(ins)}

    def cube(lits):
        r = ['-'] * len(ins)
        for s, v in lits:
            r[col[s]] = str(v)
        return ''.join(r)

    def carry(i):
        # c_i = sum over j < i of a_j & b_j & (a_k | b_k for j < k < i)
        terms = []
        for j in range(i):
            mids = range(j + 1, i)
            for pick in itertools.product('ab', repeat=len(mids)):
                terms.append([('a%d' % j, 1), ('b%d' % j, 1)] + [('%s%d' % (p, k), 1) for p, k in zip(pick, mids)])
        return terms

    load = [[('en', 1), (s, 1)] for s in regs]      # en and not all zero
    outs = []
    for i in range(n):
        x2 = [t + [('b%d' % i, 1)] for t in load]
        if i == 0:
            x2.append([('en', 1)] + [(s, 0) for s in regs])
        outs.append(('a%d.d.X1' % i, [[('a%d' % i, 1), ('en', 0)]] + [t + [('a%d' % i, 1)] for t in load]))
        outs.append(('a%d.d.X2' % i, x2))
        if i:
            outs.append(('a%d.d.X3' % i, [t + c for t in load for c in carry(i)]))
        outs += [('a%d.ar' % i, [[('rst', 1)]]), ('a%d.c' % i, [[('clk', 1)]])]
    for i in range(n):
        outs.append(('b%d.d' % i, [[('b%d' % i, 1), ('en', 0)]] + [t + [('a%d' % i, 1)] for t in load]))
        outs += [('b%d.ar' % i, [[('rst', 1)]]), ('b%d.c' % i, [[('clk', 1)]])]
    outs += [('y%d' % i, [[('a%d' % i, 1)]]) for i in range(n)]
    pins = ['clk', 'en', 'rst'] + ['y%d' % i for i in range(n)]
    body = ['%s %s' % (cube(t), ''.join('1' if j == k else '0' for j in range(len(outs))))
            for k, (_, terms) in enumerate(outs) for t in terms]
    lines = ['#$ DEVICE %s' % device,
             '#$ PINS %d %s' % (len(pins), ' '.join(p + '+:0' for p in pins)),
             '#$ NODES %d %s' % (len(regs), ' '.join(r + '+:0' for r in regs)),
             '.i %d' % len(ins), '.o %d' % len(outs), '.type f', '.ilb ' + ' '.join(ins),
             '.ob ' + ' '.join(name for name, _ in outs), '.phase ' + '1' * len(outs), '.p %d' % len(body)]
    return '\n'.join(lines + body + ['.e']) + '\n'


def adder(sim, n):
    """the registers of adder_pla(n): a reloads 1 from 0, and while en
    a takes a + b and b takes a"""
    rng = random.Random(7)
    mask = (1 << n) - 1
    sim.set(rst=1, en=0, clk=0)
    sim.step()
    sim.set(rst=0)
    sim.step()
    a = b = 0
    sim.check('reset', **{'y%d' % i: False for i in range(n)})
    for k in range(400):
        en = rng.random() < 0.9
        if k % 97 == 96:            # from 0 again
            sim.set(rst=1)
            sim.step()
            sim.set(rst=0)
            a = b = 0
        sim.set(en=en)
        sim.clock()
        if en:
            a, b = (1, 0) if a == b == 0 else ((a + b) & mask, a)
        sim.check('clock %d, en %d' % (k, en), **{'y%d' % i: bool(a >> i & 1) for i in range(n)})


def child_seconds():
    if resource is None:
        return 0.0
    usage = resource.getrusage(resource.RUSAGE_CHILDREN)
    return usage.ru_utime + usage.ru_stime


def main():
    bindir = Path(sys.argv[1]).resolve()

    def run(args, cwd, expected=0):
        p = subprocess.run([str(bindir / args[0])] + args[1:], cwd=cwd,
                           capture_output=True, text=True)
        out = p.stdout + p.stderr
        if expected is not None:
            assert p.returncode == expected, '%s: exit %d\n%s' % (' '.join(args), p.returncode, out)
        return out

    with tempfile.TemporaryDirectory(prefix='xc95fit_fit_') as tmp:
        root = Path(tmp)
        blocks = {}
        for name, model in [('fit_count', count), ('fit_wide', wide), ('fit_bidir', bidir),
                            ('fit_locks', locks), ('fit_wide_spread', wide), ('fit_gsrgts', gsrgts),
                            ('fit_xc95', xc95)]:
            work = root / name
            work.mkdir()
            if name == 'fit_wide_spread':
                text = (DESIGNS / 'fit_wide.pld').read_text().replace('Name fit_wide;', 'Name fit_wide_spread;')
                (work / (name + '.pld')).write_text(text + 'property xilinx { spread = on };\n')
            else:
                shutil.copy(DESIGNS / (name + '.pld'), work)
            out = run(['cupl', '-jx', name + '.pld'], work)
            assert '%s.jed written' % name in out, out[-2000:]
            report = (work / (name + '.fit')).read_text()
            sim = Sim(bindir, work, name + '.jed', report)
            model(sim)
            steps = sim.run()
            used = re.search(r'Total\s+(\d+)/\d+\s+(\d+)/\d+', report)
            print('%s: %s macrocells, %s product terms; %d checks' % (
                name, used.group(1), used.group(2), steps), flush=True)
            blocks[name] = [int(m.group(1)) for m in re.finditer(r'^\s+FB\d+\s+(\d+)/18', report, re.M)]
            assert ('Placement: spread over the function blocks' in report) == (name == 'fit_wide_spread'), report
            if name == 'fit_wide_spread':
                packed, spread = blocks['fit_wide'], blocks[name]
                assert sum(packed) == sum(spread), (packed, spread)
                assert sum(n > 0 for n in spread) > sum(n > 0 for n in packed), (packed, spread)
                assert max(spread) < max(packed), (packed, spread)
                # the same from the command line
                again = run(['xc95fit', name + '.pla', '-spread', '-o', 'again.jed'], work)
                assert 'again.jed written' in again, again
                assert (work / 'again.jed').read_bytes() == (work / (name + '.jed')).read_bytes()
                # -str spread OFF wins over the property
                packed_again = run(['xc95fit', name + '.pla', '-str', 'spread', 'OFF', '-o', 'packed.jed'], work)
                assert 'Placement:' not in (work / 'packed.fit').read_text(), packed_again
            if name == 'fit_locks':
                for pin, sig in [('P2', 'a'), ('P11', 'x'), ('P100', 'y'), ('P140', 'z'),
                                 ('P30', 'clk')]:
                    assert re.search(r'^\s+%s\s+\S+\s+\S+\s+%s$' % (pin, sig), report, re.M), (pin, report)
                assert re.search(r'GCK\d\s+clk', report), report
            if name == 'fit_gsrgts':
                # the reset pin, which feeds the global set/reset; the
                # output enables are product terms of that pin
                pins = re.findall(r'^\s+(P\d+)\s+\S+\s+\S+\s+r$', report, re.M)
                assert pins == ['P99'], (pins, report)
                assert re.search(r'^\s+GSR\s+r$', report, re.M), report
                assert not re.search(r'^\s+GTS\d\s+r$', report, re.M), report

        # the XC9500
        for name, model, parts in XC9500_FITS:
            work = root / name
            for part in parts:
                out = run(['xc95fit', name + '.pla', '-p', part, '-o', part + '.jed'], work)
                assert part + '.jed written' in out, out
                report = (work / (part + '.fit')).read_text()
                assert 'Device:  ' + part.replace('-', '') in report or part in report, report[:300]
                sim = Sim(bindir, work, part + '.jed', report)
                model(sim)
                steps = sim.run()
                used = re.search(r'Total\s+(\d+)/\d+\s+(\d+)/\d+', report)
                print('%s on %s: %s macrocells, %s product terms; %d checks' % (
                    name, part, used.group(1), used.group(2), steps), flush=True)

        # ten sums of about twenty terms: packed into two blocks, one of
        # them full to its last terms, the chains of its sums reach far
        work = root / 'chains'
        work.mkdir()
        rng = random.Random(4)
        names = ['i%d' % k for k in range(9)] + ['o%d' % k for k in range(10)]
        lines = ['#$ DEVICE xc95144xltq100', '#$ PINS %d %s' % (len(names), ' '.join(n + '+:0' for n in names)),
                 '.i 9', '.o 10', '.type f', '.ilb ' + ' '.join(names[:9]), '.ob ' + ' '.join(names[9:]),
                 '.phase ' + '1' * 10]
        sums = []
        for o in range(10):
            cubes = []
            for _ in range(22):
                cube = ['-'] * 9
                for v in rng.sample(range(9), rng.choice([3, 4, 5])):
                    cube[v] = rng.choice('01')
                cubes.append(''.join(cube))
                lines.append('%s %s' % (cubes[-1], ''.join('1' if j == o else '0' for j in range(10))))
            sums.append(cubes)
        (work / 'chains.pla').write_text('\n'.join(lines + ['.e']) + '\n')
        run(['xc95fit', 'chains.pla', '-str', 'timing_report', 'ON', '-str', 'tPD', '10'], work)
        report = (work / 'chains.fit').read_text()
        tpd = [float(m.group(1)) for m in re.finditer(r'^P\d+\s+o\d+\s+C\s+\w+\s+([\d.]+)', report, re.M)]
        assert len(tpd) == 10 and max(tpd) <= 11.4, (tpd, report)
        sim = Sim(bindir, work, 'chains.jed', report)
        for m in range(512):
            bits = [m >> (8 - k) & 1 for k in range(9)]
            sim.set(**{'i%d' % k: bits[k] for k in range(9)})
            sim.step()
            sim.check('inputs %d' % m, **{'o%d' % o: any(all(c == '-' or int(c) == bits[k] for k, c in enumerate(cube))
                                                         for cube in sums[o]) for o in range(10)})
        print('chains: %d checks, slowest %.1f ns' % (sim.run(), max(tpd)), flush=True)

        # every 5 V entry of cupl
        for device in ['xc9536pc44', 'xc9536vq44', 'xc9572pc84', 'xc9572pq100', 'xc95108pc84',
                       'xc95108pq100', 'xc95108pq160', 'xc95144pq100', 'xc95144pq160', 'xc95216pq160',
                       'xc95216hq208', 'xc95288hq208', 'xc95180pq160', 'xc95180hq208']:
            work = root / ('entry_' + device)
            work.mkdir()
            (work / 'e.pld').write_text('Name e; Device %s;\npin = clk; pin = a; pin = b; pin = q; pin = y;\n'
                                        'q.d = a $ q; q.ck = clk;\ny = a & b # q;\n' % device)
            out = run(['cupl', '-jx', 'e.pld'], work, expected=None)
            if device.startswith('xc95180'):
                assert "'%s': the XC95180 cannot be fitted; there is no device data for it" % device in out, \
                    out[-2000:]
                assert not (work / 'e.jed').exists()
                continue
            assert 'e.jed written' in out, out[-2000:]
            report = (work / 'e.fit').read_text()
            sim = Sim(bindir, work, 'e.jed', report)
            sim.set(clk=0, a=0, b=0)
            sim.step()
            sim.check('reset', q=0, y=0)
            sim.set(a=1)
            sim.step()
            sim.check('a', y=0)
            sim.set(b=1)
            sim.step()
            sim.check('a & b', y=1)
            sim.clock()
            sim.check('q set', q=1)
            sim.set(a=0, b=0)
            sim.step()
            sim.check('q', y=1)
            sim.run()
        print('cupl entries of the XC9500: fitted, XC95180 refused')

        # the interconnect of the XC9500: a wired AND of several
        # macrocells, a macrocell that drives it while its output enable
        # is on
        for name, model, opts, line, mcs, plain in (
                ('fit_wand', wand, [], 'Wired ANDs on the interconnect: 1, in place of 1 macrocell', 43, 44),
                ('fit_gated', gated, ['-optimize', 'density'],
                 'Nodes whose output enable gates the interconnect: 1', 7, 7)):
            work = root / name
            work.mkdir()
            shutil.copy(DESIGNS / (name + '.pld'), work)
            out = run(['cupl', '-jx', name + '.pld'], work)
            assert '%s.jed written' % name in out, out[-2000:]
            out = run(['xc95fit', name + '.pla'] + opts, work)
            assert ': %d macrocells' % mcs in out, out
            report = (work / (name + '.fit')).read_text()
            assert line in report, report
            assert 'The interconnect saves ' in report, report
            dump = run(['xc95fit', '-dump', name + '.jed'], work)
            if name == 'fit_wand':
                assert re.search(r'^uim \d+ \d+( FB\d+_\d+){2,}$', dump, re.M), dump
                assert re.search(r'^mc FB\d+_\d+ .*uimoe=vcc uiminv', dump, re.M), dump
                assert re.search(r'^\s+FB\d+ input \d+\s+wired AND \S+ = !?q\d+ \(FB', report, re.M), report
            else:
                assert re.search(r'^mc FB\d+_\d+ .*uimoe=oe', dump, re.M), dump
                assert re.search(r'^\s+FB\d+_\d+\s+drives n while its output enable is on$', report, re.M), report
            sim = Sim(bindir, work, name + '.jed', report)
            model(sim)
            steps = sim.run()
            # without the interconnect: no less, and the same behaviour
            out = run(['xc95fit', name + '.pla', '-nouim', '-o', 'plain.jed'] + opts, work)
            assert ': %d macrocells' % plain in out, out
            report = (work / 'plain.fit').read_text()
            assert 'interconnect' not in report.split('\nPins\n')[0], report
            dump = run(['xc95fit', '-dump', 'plain.jed'], work)
            assert 'uimoe=oe' not in dump and 'uiminv' not in dump and not re.search(r'^uim \d+ \d+( FB\d+_\d+){2,}$', dump, re.M), dump
            sim = Sim(bindir, work, 'plain.jed', report)
            model(sim)
            steps += sim.run()
            print('%s: %d macrocells (%d without the interconnect); %d checks' % (name, mcs, plain, steps),
                  flush=True)

        # outputs that read their registers as one wired AND, where the
        # blocks run out of inputs
        work = root / 'fit_wreads'
        work.mkdir()
        rng = random.Random(7)
        values = rng.sample(range(1 << 21), 32)
        lines = ['Name fit_wreads;', 'Device xc9536pc44;', 'pin = clk;', 'pin = [x0..20];', 'pin = [y0..3];',
                 'pinnode = [q0..31];', '[q0..31].ck = clk;']
        for i, v in enumerate(values):
            lines.append('q%d.d = %s;' % (i, ' & '.join(('' if v >> j & 1 else '!') + 'x%d' % j
                                                       for j in range(21))))
        for k in range(4):
            lines.append('y%d = %s;' % (k, ' # '.join('q%d' % i for i in range(8 * k, 8 * k + 8))))
        (work / 'fit_wreads.pld').write_text('\n'.join(lines) + '\n')
        out = run(['cupl', '-jx', 'fit_wreads.pld'], work)
        assert 'fit_wreads.jed written' in out, out[-2000:]
        out = run(['xc95fit', 'fit_wreads.pla'], work)
        assert ': 36 macrocells, 36 product terms' in out, out
        report = (work / 'fit_wreads.fit').read_text()
        assert 'Wired ANDs read in place of macrocell outputs (too many inputs for the blocks): 4' in report, report
        for k in range(4):
            line = r'^\s+FB\d+ input \d+\s+wired AND y%d\$and = !q%d \(FB\d+_\d+\)( & !q\d+ \(FB\d+_\d+\)){7}$'
            assert re.search(line % (k, 8 * k), report, re.M), report
        dump = run(['xc95fit', '-dump', 'fit_wreads.jed'], work)
        assert len(re.findall(r'^uim \d+ \d+( FB\d+_\d+){8}$', dump, re.M)) == 4, dump
        assert len(re.findall(r'^mc FB\d+_\d+ .*uimoe=vcc uiminv', dump, re.M)) == 32, dump
        sim = Sim(bindir, work, 'fit_wreads.jed', report)

        def levels(v):
            return {'x%d' % j: v >> j & 1 for j in range(21)}

        sim.set(clk=0, **levels(rng.getrandbits(21) | 1))
        sim.clock()
        for i in list(range(32)) + rng.sample(range(32), 32):
            sim.set(**levels(values[i]))
            sim.clock()
            sim.check('q%d' % i, **{'y%d' % k: k == i // 8 for k in range(4)})
            v = rng.getrandbits(21)
            sim.set(**levels(v))
            sim.clock()
            sim.check('q%d cleared' % i, **{'y%d' % k: any(values[j] == v for j in range(8 * k, 8 * k + 8))
                                            for k in range(4)})
        steps = sim.run()
        out = run(['xc95fit', 'fit_wreads.pla', '-nouim', '-o', 'plain.jed'], work, expected=1)
        assert 'the design does not fit' in out, out
        print('fit_wreads: 36 macrocells, 4 wired ANDs read; %d checks' % steps, flush=True)

        # five sums of 32 terms that cannot be merged (minterms at least
        # two inputs apart): two fill most of a block, the fifth is split
        work = root / 'split'
        work.mkdir()
        rng = random.Random(1)
        even = [m for m in range(1024) if bin(m).count('1') % 2 == 0]
        sums = [set(rng.sample(even, 32)) for _ in range(5)]
        names = ['i%d' % k for k in range(10)] + ['o%d' % k for k in range(5)]
        lines = ['#$ DEVICE xc9536xlvq44', '#$ PINS %d %s' % (len(names), ' '.join(n + '+:0' for n in names)),
                 '.i 10', '.o 5', '.type f', '.ilb ' + ' '.join(names[:10]), '.ob ' + ' '.join(names[10:]),
                 '.phase 11111']
        lines += ['%s %s' % (format(m, '010b'), ''.join('1' if m in s else '0' for s in sums))
                  for m in range(1024) if any(m in s for s in sums)]
        (work / 'split.pla').write_text('\n'.join(lines + ['.e']) + '\n')
        out = run(['xc95fit', 'split.pla'], work)
        assert re.search(r': 6 macrocells, \d+ product terms; split.jed written', out), out
        report = (work / 'split.fit').read_text()
        assert re.search(r'^\s+FB\d+_\d+\s+comb\s+\d+\s+o\d_PART \(buried\)$', report, re.M), report
        sim = Sim(bindir, work, 'split.jed', report)
        for m in range(1024):
            sim.set(**{'i%d' % k: m >> (9 - k) & 1 for k in range(10)})
            sim.step()
            sim.check('inputs %d' % m, **{'o%d' % j: m in sums[j] for j in range(5)})
        print('split: %d checks' % sim.run(), flush=True)

        # a pin the package does not have
        work = root / 'badpin'
        work.mkdir()
        (work / 'badpin.pld').write_text(
            'Name badpin; Device xc9536xlvq44;\npin 45 = a; pin 2 = y;\ny = a;\n')
        out = run(['cupl', '-jx', 'badpin.pld'], work, expected=None)
        assert 'a: pin 45 is not a pin of the package' in out, out[-2000:]
        assert 'Fitter could not fit design' in out, out[-2000:]
        out = run(['xc95fit', 'badpin.pla'], work, expected=2)
        assert 'pin 45 is not a pin of the package' in out, out
        print('badpin: refused')

        # a signal on a pin the package leaves unconnected (XC9572 PQ100
        # pin 4, XC95108 PQ160 pin 3): cupl accepts it, xc95fit does not
        for device, pin in [('xc9572pq100', 4), ('xc95108pq160', 3)]:
            work = root / ('nc_' + device)
            work.mkdir()
            (work / 'nc.pld').write_text('Name nc; Device %s;\npin %d = a; pin 5 = b; pin 6 = y;\ny = a & b;\n'
                                         % (device, pin))
            out = run(['cupl', '-jx', 'nc.pld'], work, expected=None)
            assert 'a: pin %d is not connected in the package' % pin in out, out[-2000:]
            assert 'Fitter could not fit design' in out, out[-2000:]
            assert not (work / 'nc.jed').exists()
            print('%s pin %d: refused' % (device, pin))

        # too large: a shift register of 41 stages on the 36 macrocells of
        # the XC9536XL
        work = root / 'large'
        work.mkdir()
        lines = ['Name large; Device xc9536xlvq44;', 'pin = clk; pin = i; pin = o;',
                 'pinnode = [s0..39];', 's0.d = i; s0.ck = clk;']
        for k in range(1, 40):
            lines.append('s%d.d = s%d; s%d.ck = clk;' % (k, k - 1, k))
        lines.append('o.d = s39; o.ck = clk;')
        (work / 'large.pld').write_text('\n'.join(lines) + '\n')
        out = run(['cupl', '-jx', 'large.pld'], work, expected=None)
        assert 'Fitter could not fit design' in out, out[-2000:]
        out = run(['xc95fit', 'large.pla'], work, expected=1)
        assert 'the design does not fit' in out, out
        print('large: does not fit')

        # an adder with its carries multiplied out: the carries of the low
        # bits become nodes of their own, so it fits; the same functions
        # are split in every mapping, which is done in bounded time
        work = root / 'adder'
        work.mkdir()

        def timed(args, expected, limit):
            """run args, again if the first run took more than limit
            seconds of processor time; the output and the time of the
            last run"""
            for attempt in range(2):
                before = child_seconds()
                out = run(args, work, expected)
                seconds = child_seconds() - before
                if seconds < limit:
                    break
                print('%s: %.1f seconds of processor time, over %d; again' % (args[1], seconds, limit))
            assert seconds < limit, '%s: %.1f seconds of processor time' % (args[1], seconds)
            return out, seconds

        (work / 'adder.pla').write_text(adder_pla(7, 'xc9536xlvq44'))
        out, seconds = timed(['xc95fit', 'adder.pla'], 0, 45)
        assert 'adder.jed written' in out, out
        used = re.search(r'(\d+) macrocells, (\d+) product terms', out)
        assert int(used.group(1)) <= 24 and int(used.group(2)) <= 120, out
        sim = Sim(bindir, work, 'adder.jed', (work / 'adder.fit').read_text())
        adder(sim, 7)
        print('adder: %s macrocells, %s product terms; %d checks (%.1f seconds)' % (
            used.group(1), used.group(2), sim.run(), seconds))
        # nine bits are too many for the XC9536XL: said in bounded time
        (work / 'adder9.pla').write_text(adder_pla(9, 'xc9536xlvq44'))
        out, seconds = timed(['xc95fit', 'adder9.pla'], 1, 100)
        assert 'the design does not fit' in out, out
        print('adder9: does not fit (%.1f seconds)' % seconds)
    print('xc95fit_fit: ok')


if __name__ == '__main__':
    main()
