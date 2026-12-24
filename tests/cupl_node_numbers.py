#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Buried nodes numbered above 255 compile, fit and behave as designed.

cupl compares pin and node numbers whole, and the fitter entries number one
node per macrocell after the last package pin, past 255 where the package
needs it. Each design is compiled with cupl, fitted by the fitter cupl
starts, and its fuse map is stepped with jedsim against a model:

  shift_xc95   120 unnumbered buried nodes on xc95288xlpq208 (209..328),
               a shift register from pin i to pin o, fitted by xc95fit
  numbered     PINNODE 256, 300 and 496 on xc95288xlpq208: 256 and 300
               share their low eight bits with pins 0 and 44, 496 is the
               node of the last macrocell
  shift_f1508  120 unnumbered buried nodes on f1508pqfp160 (161..280),
               the same shift register, fitted by fit1508
  shift_xc95288  287 unnumbered buried nodes on xc95288hq208 (209..495),
               every macrocell but that of pin o, fitted by xc95fit
  shift_xc95108  107 unnumbered buried nodes on xc95108pc84 (85..191)

The headers of the 5 V entries count their macrocells as internal nodes,
so the EDIF netlist cupl writes for the two 5 V designs names every node;
with 100 internal nodes it ended at pin count plus 100.

Usage: cupl_node_numbers.py <bindir>
"""
import random
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HEADER = ('Name {name}; Partno x; Date 12/12/26; Revision 01; Designer FuseCraft; '
          'Company FuseCraft; Assembly x; Location x;\nDevice {device};\n')


def shift_register(name, device, pins, length):
    clk, i, o = pins
    lines = [HEADER.format(name=name, device=device),
             'pin %d = clk; pin %d = i; pin %d = o;' % (clk, i, o)]
    lines += ['node s%d;' % k for k in range(length)]
    lines.append('s0.d = i; s0.ck = clk;')
    lines += ['s%d.d = s%d; s%d.ck = clk;' % (k, k - 1, k) for k in range(1, length)]
    lines.append('o = s%d;' % (length - 1))
    return '\n'.join(lines) + '\n'


NUMBERED = HEADER.format(name='numbered', device='xc95288xlpq208') + '''
pin 44 = clk; pin [3, 4, 5] = [a, b, c]; pin 6 = y; pin 7 = z;
pinnode 256 = m0; pinnode 300 = m1; pinnode 496 = m2;
m0.d = a $ b;  m0.ck = clk;
m1.d = m0 & c; m1.ck = clk;
m2.d = m1 # a; m2.ck = clk;
y = m2;
z = m0 $ m1;
'''


class Sim:
    """jedsim commands on the .pld names of a fuse map, run at once"""

    def __init__(self, bindir, work, jed):
        self.bindir, self.work, self.jed = bindir, work, jed
        self.commands, self.expect, self.lines = [], [], 0

    def set(self, **levels):
        self.commands.append('set ' + ' '.join('%s=%d' % (k, v) for k, v in levels.items()))

    def clock(self):
        self.commands.append('clock clk')
        self.lines += 1

    def check(self, what, **levels):
        self.expect.append((self.lines - 1, what, levels))

    def run(self):
        p = subprocess.run([str(self.bindir / 'jedsim'), '-e', ';'.join(self.commands), self.jed],
                           cwd=self.work, capture_output=True, text=True, timeout=120)
        assert p.returncode == 0, p.stdout + p.stderr
        shows = [line for line in p.stdout.splitlines() if '| out:' in line]
        assert len(shows) == self.lines, (len(shows), self.lines, p.stdout[-2000:])
        for index, what, levels in self.expect:
            got = dict(w.split('=') for w in shows[index].split('| out:')[1].split())
            for pin, want in levels.items():
                assert got.get(pin) == ('H' if want else 'L'), '%s: %s: %s is %s, want %d\n%s' % (
                    self.jed, what, pin, got.get(pin), want, shows[index])
        return len(self.expect)


def shift_model(sim, length):
    rng = random.Random(length)
    bits = []
    for n in range(length + 80):
        bit = rng.random() < 0.5
        bits.append(bit)
        sim.set(i=bit)
        sim.clock()
        if n >= length - 1:
            sim.check('clock %d' % n, o=bits[n - length + 1])


def numbered_model(sim):
    rng = random.Random(3)
    m0 = m1 = m2 = False
    sim.set(a=0, b=0, c=0)
    for n in range(64):
        a, b, c = (rng.random() < 0.5 for _ in range(3))
        sim.set(a=a, b=b, c=c)
        sim.clock()
        m0, m1, m2 = a != b, m0 and c, m1 or a
        sim.check('clock %d' % n, y=m2, z=m0 != m1)


def edif_nodes(text):
    """The buried-node instances of an EDIF netlist"""
    return set(re.findall(r'\(Instance &PIN_(s\d+)\s', text))


def nodes(text, keyword):
    """name -> number of the buried nodes of a PLA or TT2 file"""
    line = next(l for l in text.splitlines() if l.startswith('#$ ' + keyword))
    return {m.group(1): int(m.group(2)) for m in re.finditer(r'(\w+)[+-]:(\d+)', line)}


def main():
    bindir = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix='cupl_node_numbers_') as tmp:
        root = Path(tmp)
        cases = [('shift_xc95', shift_register('shift_xc95', 'xc95288xlpq208', (44, 3, 4), 120),
                  '.pla', range(209, 329)),
                 ('numbered', NUMBERED, '.pla', (256, 300, 496)),
                 ('shift_f1508', shift_register('shift_f1508', 'f1508pqfp160', (31, 29, 30), 120),
                  '.tt2', range(161, 281)),
                 ('shift_xc95288', shift_register('shift_xc95288', 'xc95288hq208', (44, 3, 4), 287),
                  '.pla', range(209, 496)),
                 ('shift_xc95108', shift_register('shift_xc95108', 'xc95108pc84', (9, 1, 2), 107),
                  '.pla', range(85, 192))]
        for name, text, exchange, numbers in cases:
            edif = name in ('shift_xc95288', 'shift_xc95108')
            work = root / name
            work.mkdir()
            (work / (name + '.pld')).write_text(text)
            flags = '-jxtm1' if edif else '-jm1'
            p = subprocess.run([str(bindir / 'cupl'), flags, name + '.pld'], cwd=work,
                               capture_output=True, text=True, timeout=300)
            out = p.stdout + p.stderr
            assert p.returncode == 0, out[-3000:]
            assert (work / (name + '.jed')).exists(), out[-3000:]
            # The fitter is handed every node under its own number.
            declared = nodes((work / (name + exchange)).read_text(), 'NODES')
            assert sorted(declared.values()) == list(numbers), sorted(declared.values())
            if edif:
                listed = edif_nodes((work / (name + '.edf')).read_text())
                missing = sorted(set(declared) - listed, key=lambda n: int(n[1:]))
                assert listed == set(declared), (name, len(missing), missing[:4])
            sim = Sim(bindir, work, name + '.jed')
            if name == 'numbered':
                numbered_model(sim)
            else:
                shift_model(sim, len(declared))
            print('%s: %d nodes, %d checks' % (name, len(declared), sim.run()), flush=True)
    print('cupl_node_numbers: ok')


if __name__ == '__main__':
    main()
