#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Path delays of xc95fit (timing_report, tPD, -timing).

A design with one path of each kind is fitted into an XC95144XL with
the path delays in the fit report, at each speed grade, and every delay
is compared with the sum of the speed data along the path, written out
by hand here:

  y = a & b                   pad to pad: input buffer to block input,
                              term into the sum, combinational output,
                              fast output buffer
  q.d = a, q.ck = clk         global clock: clock to output; setup and
                              hold of the data
  z = q & b                   register output through the switch matrix
  r.d = b, r.ar = rst         global set/reset to output
  t.oe = en                   global output enable
  u.oe = a & c                product term output enable
  p.ck = a & b                product term clock
  k1.d = k1 $ k0              register to register through the switch
                              matrix: the clock period
  w.d = c, w.ck = q           a derived clock: clock to output through
                              q; setup and hold against the clock of q

The grade comes from the tPD option or property, else from the part
name, else it is the fastest; a grade the device does not have is an
error. -timing prints the path delays of a fuse map: the configurations
comb.cfg (low-power terms, slow slew), export.cfg (terms taken from one
and two macrocells away) and regs.cfg (clock enable, product term clock,
set and reset, inverted clock) are checked with it.

wide.pld: a sum of 14 terms takes 9 from its neighbours; with one
lender on each side each term is one hop away.

paths5.pld does the same for an XC9572 (5 V XC9500) at its three
grades. A register output reaches the logic of its own block by local
feedback (f) and other blocks through the interconnect (z); a set/reset
term (s) takes the delay of a term into the sum. The configuration
xc9500.cfg is timed with -timing: a sum of macrocell outputs from the
wired AND of the interconnect, low-power terms, slow slew.

wand5.pld: the AND of forty registers on the XC9572, five of them in a
wired AND of the interconnect, which takes the delay of the interconnect
as one macrocell does: one level of logic, two with -nouim. gated5.pld
(-optimize density): a node whose macrocell drives the interconnect only
while its output enable term is on; the enable reaches the reading
block through the term and the interconnect.

A set or reset term of the XC9500 is a term like those of the sum and
has their delay, in high performance or low power: the configuration
written by SR5_CFG resets one register by a high-performance term and
sets another by a low-power one, on every 5 V part, and -timing must
give the set/reset path delays of SR5 (input pad, term, register, fast
output buffer) at every grade.

Usage: xc95fit_timing.py <bindir>
"""
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent

# speed data in ns, by grade
SPEED = {
    5: dict(CLK_Q=0.4, COMB=0.5, EXP_D=0.7, EXP_EXP=0.3, FCLK=1.1, FOE=4.0, FSR=2.0, IMUX=1.5, HP=1.0,
            LP=5.0, PT_CE=1.0, PT_CLK=1.6, PT_OE=5.5, PT_SR=1.0, FAST=2.0, SLOW=5.0, SR_Q=6.0, UIM=1.9,
            SU=2.3, H=1.4, SU_CE=2.3, W=2.8, W_PT=5.0),
    7: dict(CLK_Q=0.5, COMB=1.3, EXP_D=0.8, EXP_EXP=0.3, FCLK=1.5, FOE=5.0, FSR=3.1, IMUX=2.3, HP=1.4,
            LP=6.4, PT_CE=1.4, PT_CLK=2.4, PT_OE=7.2, PT_SR=1.4, FAST=2.5, SLOW=6.5, SR_Q=6.4, UIM=3.5,
            SU=2.6, H=2.2, SU_CE=2.6, W=4.0, W_PT=6.5),
    10: dict(CLK_Q=1.0, COMB=1.7, EXP_D=1.0, EXP_EXP=0.4, FCLK=1.8, FOE=7.0, FSR=4.5, IMUX=3.5, HP=1.8,
             LP=7.3, PT_CE=1.8, PT_CLK=2.7, PT_OE=7.5, PT_SR=1.8, FAST=3.0, SLOW=7.5, SR_Q=7.0, UIM=4.2,
             SU=3.0, H=3.5, SU_CE=3.0, W=4.5, W_PT=7.0),
}

# XC9572, in ns, by grade
SPEED5 = {
    7: dict(CLK_Q=0.5, COMB=0.5, FCLK=1.5, FOE=5.5, FSR=4.5, IMUX=2.5, HP=2.0, LP=10.0, PT_CLK=3.0, PT_OE=7.0,
            PT_SR=2.0, FAST=2.5, SLOW=6.5, SR_Q=6.5, UIM=8.0, FBK=4.0, SU=1.5, H=3.0, W=4.0),
    10: dict(CLK_Q=0.5, COMB=1.0, FCLK=2.5, FOE=6.0, FSR=6.0, IMUX=3.5, HP=2.5, LP=11.0, PT_CLK=3.0, PT_OE=6.5,
             PT_SR=2.5, FAST=3.0, SLOW=7.5, SR_Q=7.0, UIM=9.5, FBK=3.5, SU=2.5, H=3.5, W=4.5),
    15: dict(CLK_Q=0.5, COMB=3.0, FCLK=3.0, FOE=11.0, FSR=7.5, IMUX=4.5, HP=3.0, LP=11.5, PT_CLK=2.5, PT_OE=9.5,
             PT_SR=3.0, FAST=4.5, SLOW=9.5, SR_Q=8.0, UIM=11.0, FBK=3.5, SU=3.5, H=4.5, W=5.0),
}

# XC9500 set/reset paths in ns: input pad through a high-performance and
# a low-power set or reset term to the fast output, by part and grade
SR5 = {
    'xc9536-pc44': {5: (10.5, 18.5), 7: (13.5, 21.5), 10: (16.0, 24.5), 15: (20.0, 28.5)},
    'xc9572-pc84': {7: (13.5, 21.5), 10: (16.0, 24.5), 15: (20.0, 28.5)},
    'xc95108-pc84': {7: (13.5, 21.5), 10: (16.0, 24.5), 15: (20.0, 28.5), 20: (24.0, 32.5)},
    'xc95144-pq100': {7: (13.5, 21.5), 10: (16.0, 24.5), 15: (20.0, 28.5)},
    'xc95216-hq208': {10: (16.0, 24.5), 15: (20.0, 28.5), 20: (24.0, 32.5)},
    'xc95288-hq208': {10: (16.0, 24.5), 15: (20.0, 28.5), 20: (24.0, 32.5)},
}

# FB2_2 is reset by a & b (pads of FB1_2 and FB1_5) through a
# high-performance term, FB2_5 set by a & !b through a low-power one
SR5_CFG = """\
device {part}
global fclk0=gclk0
fb 2 enable
mc FB2_2 pt0=sum pt0hp pt2=special pt2hp clk=fclk0 rst=pt out=ff reg=dff ioboe=vcc slew=fast
pt FB2_2 0 pad:FB1_8
pt FB2_2 2 pad:FB1_2 pad:FB1_5
mc FB2_5 pt0=sum pt3=special clk=fclk0 set=pt out=ff reg=dff ioboe=vcc slew=fast
pt FB2_5 0 pad:FB1_8
pt FB2_5 3 pad:FB1_2 !pad:FB1_5
"""

DESIGN5 = """\
Name paths5; Device xc9572pc84;
pin 9 = clk; pin 74 = rst; pin 76 = en;
pin 1 = a; pin 2 = b; pin 3 = c;
pin 17 = y; pin 4 = q; pin 19 = z; pin 5 = f; pin 21 = r; pin 25 = s; pin 26 = t; pin 31 = u; pin 32 = p;
pin 33 = n;
y = a & b;
q.d = a; q.ck = clk;
z = q & b;
f = q & c;
r.d = b; r.ck = clk; r.ar = rst;
s.d = b; s.ck = clk; s.ar = a & c;
t = a # c; t.oe = !en;
u = b; u.oe = a & c;
p.d = c; p.ck = a & b;
n.d = a; n.ck = !clk;
"""


def expected5(g):
    d = SPEED5[g]
    pad = d['IMUX'] + d['HP']
    reg = d['FCLK'] + d['CLK_Q']
    return {
        ('y', 'tPD'): pad + d['COMB'] + d['FAST'],
        ('q', 'tCO'): reg + d['FAST'],
        ('n', 'tCO'): reg + d['FAST'],
        ('f', 'tCO'): reg + d['FBK'] + d['HP'] + d['COMB'] + d['FAST'],
        ('z', 'tCO'): reg + d['UIM'] + d['HP'] + d['COMB'] + d['FAST'],
        ('r', 'tAO'): d['FSR'] + d['SR_Q'] + d['FAST'],
        ('s', 'tAO'): d['IMUX'] + d['PT_SR'] + d['SR_Q'] + d['FAST'],
        ('t', 'tOE'): d['FOE'],
        ('u', 'tOE'): d['IMUX'] + d['PT_OE'],
        ('p', 'tCO'): d['IMUX'] + d['PT_CLK'] + d['CLK_Q'] + d['FAST'],
        ('q', 'tSU'): max(0, pad + d['SU'] - d['FCLK']),
        ('q', 'tH'): max(0, d['FCLK'] + d['H'] - pad),
        ('clk', 'period'): 2 * d['W'],
    }


DESIGN = """\
Name paths; Device xc95144xltq100;
pin 22 = clk; pin 99 = rst; pin 4 = en;
pin 1 = a; pin 2 = b; pin 3 = c;
pin 11 = y; pin 12 = q; pin 13 = z; pin 14 = r; pin 15 = t; pin 16 = u; pin 17 = p; pin 19 = k0; pin 20 = k1; pin 23 = w;
y = a & b;
q.d = a; q.ck = clk;
z = q & b;
r.d = b; r.ck = clk; r.ar = rst;
t = a # c; t.oe = en;
u = b; u.oe = a & c;
p.d = c; p.ck = a & b;
k0.d = !k0; k1.d = k1 $ k0; [k0, k1].ck = clk;
w.d = c; w.ck = q;
"""


WIDE = """\
Name wide; Device xc95144xltq100;
pin 11 = v;
""" + ''.join('pin = i%d;\n' % k for k in range(28)) + \
    'v = ' + ' # '.join('i%d & i%d' % (2 * k, 2 * k + 1) for k in range(14)) + ';\n'


def expected(g):
    d = SPEED[g]
    pad = d['IMUX'] + d['HP']
    period = max(d['CLK_Q'] + d['UIM'] + d['HP'] + d['SU'], 2 * d['W'])
    qclk = d['CLK_Q'] + d['UIM'] + d['PT_CLK']     # the clock of w from the clock of q
    return {
        ('y', 'tPD'): pad + d['COMB'] + d['FAST'],
        ('q', 'tCO'): d['FCLK'] + d['CLK_Q'] + d['FAST'],
        ('z', 'tCO'): d['FCLK'] + d['CLK_Q'] + d['UIM'] + d['HP'] + d['COMB'] + d['FAST'],
        ('z', 'tPD'): pad + d['COMB'] + d['FAST'],
        ('r', 'tAO'): d['FSR'] + d['SR_Q'] + d['FAST'],
        ('t', 'tOE'): d['FOE'],
        ('u', 'tOE'): d['IMUX'] + d['PT_OE'],
        ('p', 'tCO'): d['IMUX'] + d['PT_CLK'] + d['CLK_Q'] + d['FAST'],
        ('q', 'tSU'): max(0, pad + d['SU'] - d['FCLK']),
        ('q', 'tH'): max(0, d['FCLK'] + d['H'] - pad),
        ('p', 'tSU'): max(0, pad + d['SU'] - d['IMUX'] - d['PT_CLK']),
        ('p', 'tH'): max(0, d['IMUX'] + d['PT_CLK'] + d['H'] - pad),
        ('clk', 'period'): period,
        ('w', 'tCO'): d['FCLK'] + qclk + d['CLK_Q'] + d['FAST'],
        ('w', 'tSU'): max(0, pad + d['SU'] - qclk),
        ('w', 'tH'): max(0, qclk + d['H'] - pad),
        ('q', 'derived period'): 2 * d['W_PT'],
    }


def num(v):
    return None if v == '-' else float(v)


def parse(text):
    """{(name, column): ns} of the path delay section"""
    start = text.index('** Path Delays **')
    got, part = {}, None
    for line in text[start:].splitlines():
        if line in ('Outputs', 'Registers', 'Clock frequency', 'Derived clocks'):
            part = line
            continue
        if not line.strip():
            part = None
            continue
        f = line.split()
        if part == 'Outputs' and f[0] != 'Pin':
            for col, i in (('tPD', 4), ('tCO', 6), ('tAO', 8), ('tOE', 10)):
                got[(f[1], col)] = num(f[i])
        elif part == 'Registers' and f[0] != 'MC':
            got[(f[1], 'tSU')], got[(f[1], 'tH')] = num(f[5]), num(f[6])
            got[(f[1], 'tSU CE')] = num(f[8])
        elif part == 'Clock frequency':
            m = re.match(r'(\S+) .*minimum clock period ([\d.]+) ns, fMAX ([\d.]+) MHz', line)
            if m:
                got[(m.group(1), 'period')] = float(m.group(2))
                got[(m.group(1), 'fMAX')] = float(m.group(3))
        elif part == 'Derived clocks':
            m = re.match(r'(\S+) \(derived, .*minimum clock period ([\d.]+) ns', line)
            if m:
                got[(m.group(1), 'derived period')] = float(m.group(2))
    return got


def compare(what, got, want):
    bad = []
    for key, value in want.items():
        if got.get(key) is None or abs(got[key] - value) > 0.051:
            bad.append('%s %s: %s, want %.1f' % (key[0], key[1], got.get(key), value))
    assert not bad, '%s:\n  %s' % (what, '\n  '.join(bad))
    return len(want)


def main():
    bindir = Path(sys.argv[1]).resolve()

    def run(args, cwd, expected_rc=0):
        p = subprocess.run([str(bindir / args[0])] + args[1:], cwd=cwd, capture_output=True, text=True)
        out = p.stdout + p.stderr
        assert p.returncode == expected_rc, '%s: exit %d\n%s' % (' '.join(args), p.returncode, out)
        return out

    checks = 0
    with tempfile.TemporaryDirectory(prefix='xc95fit_timing_') as tmp:
        work = Path(tmp)
        (work / 'paths.pld').write_text('property xilinx { timing_report = on };\n' + DESIGN)
        out = run(['cupl', '-jx', 'paths.pld'], work)
        assert 'paths.jed written' in out, out[-2000:]
        fit = (work / 'paths.fit').read_text()
        assert 'speed grade -5 (the fastest' in fit, fit
        checks += compare('cupl, default grade', parse(fit), expected(5))
        jed = (work / 'paths.jed').read_bytes()

        # the grade: -str tPD, the part name, the property
        for args, grade in ((['-str', 'tPD', '7'], 7), (['-str', 'tPD', '10'], 10),
                            (['-p', 'xc95144xl-7-tq100'], 7), (['-p', 'xc95144xl-10-tq100', '-str', 'tPD', '5'], 5)):
            run(['xc95fit', 'paths.pla'] + args, work)
            fit = (work / 'paths.fit').read_text()
            assert 'speed grade -%d' % grade in fit, (args, fit)
            assert (work / 'paths.jed').read_bytes() == jed, args
            checks += compare(' '.join(args), parse(fit), expected(grade))
        pla = (work / 'paths.pla').read_text()
        (work / 'prop.pla').write_text(pla.replace('#$ PROPERTY xilinx timing_report = on',
                                                   '#$ PROPERTY xilinx timing_report = on\n'
                                                   '#$ PROPERTY xilinx tPD = 10;'))
        run(['xc95fit', 'prop.pla'], work)
        checks += compare('PROPERTY tPD', parse((work / 'prop.fit').read_text()), expected(10))

        # without timing_report, no section; a grade the part has not
        out = run(['xc95fit', 'paths.pla', '-str', 'timing_report', 'OFF'], work)
        assert '** Path Delays **' not in (work / 'paths.fit').read_text()
        out = run(['xc95fit', 'paths.pla', '-str', 'tPD', '6'], work, expected_rc=2)
        assert 'xc95144xl has no speed grade -6 (-5 -7 -10)' in out, out
        out = run(['xc95fit', 'paths.pla', '-str', 'bogus', 'ON'], work, expected_rc=2)
        assert 'unknown option -str bogus' in out, out
        (work / 'bogus.pla').write_text(pla.replace('#$ PROPERTY xilinx timing_report = on',
                                                    '#$ PROPERTY xilinx bogus = on'))
        out = run(['xc95fit', 'bogus.pla'], work)
        assert 'PROPERTY xilinx bogus is not known and ignored' in out, out

        # -timing on fuse maps written from configurations (grade -10 from
        # the part name): low-power terms, slow slew, borrowed terms
        d = SPEED[10]
        lp = d['IMUX'] + d['LP'] + d['COMB']
        for cfg, want in (
                ('comb', {('FB3_5', 'tPD'): lp + d['FAST'], ('FB3_6', 'tPD'): lp + d['FAST'],
                          ('FB3_9', 'tPD'): lp + d['SLOW']}),
                ('export', {('FB3_6', 'tPD'): lp + d['EXP_D'] + d['SLOW'],
                            ('FB3_12', 'tPD'): lp + d['EXP_D'] + d['EXP_EXP'] + d['SLOW'],
                            ('FB3_14', 'tPD'): lp + d['EXP_D'] + d['SLOW'],
                            ('FB4_2', 'tPD'): lp + d['EXP_D'] + d['EXP_EXP'] + d['SLOW']}),
                ('regs', {('FB3_5', 'tCO'): d['FCLK'] + d['CLK_Q'] + d['SLOW'],
                          ('FB3_5', 'tSU'): d['IMUX'] + d['LP'] + d['SU'] - d['FCLK'],
                          ('FB3_9', 'tCO'): d['IMUX'] + d['PT_CLK'] + d['CLK_Q'] + d['SLOW'],
                          ('FB3_11', 'tCO'): d['FCLK'] + d['CLK_Q'] + d['SLOW'],
                          ('FB3_12', 'tSU CE'): d['IMUX'] + d['PT_CE'] + d['SU_CE'] - d['FCLK'],
                          ('FB3_14', 'tAO'): d['FSR'] + d['SR_Q'] + d['SLOW'],
                          ('FB3_15', 'tAO'): d['IMUX'] + d['PT_SR'] + d['SR_Q'] + d['SLOW']}),
                ('oe', {('FB3_5', 'tOE'): d['IMUX'] + d['PT_OE'], ('FB3_9', 'tOE'): d['FOE']})):
            shutil.copy(ROOT / 'xc95fit' / (cfg + '.cfg'), work)
            run(['xc95fit', '-config', cfg + '.cfg', '-o', cfg + '.jed'], work)
            out = run(['xc95fit', '-timing', cfg + '.jed'], work)
            assert 'speed grade -10' in out, out
            checks += compare('-timing ' + cfg, parse(out), want)
        out = run(['xc95fit', '-timing', 'export.jed', '-o', 'missing/report.txt'], work, expected_rc=2)
        assert 'cannot write missing/report.txt' in out, out
        out = run(['xc95fit', '-timing', 'export.jed', '-str', 'tPD', '5'], work)
        d = SPEED[5]
        checks += compare('-timing -str tPD 5', parse(out),
                          {('FB4_2', 'tPD'): d['IMUX'] + d['LP'] + d['COMB'] + d['EXP_D'] + d['EXP_EXP'] +
                           d['SLOW']})

        # a wide sum: its terms from both sides, one hop away
        (work / 'wide.pld').write_text('property xilinx { timing_report = on; tPD = 10 };\n' + WIDE)
        out = run(['cupl', '-jx', 'wide.pld'], work)
        assert 'wide.jed written' in out, out[-2000:]
        d = SPEED[10]
        checks += compare('wide sum', parse((work / 'wide.fit').read_text()),
                          {('v', 'tPD'): d['IMUX'] + d['HP'] + d['EXP_D'] + d['COMB'] + d['FAST']})

        # the XC9500: the default grade is the part's fastest
        (work / 'paths5.pld').write_text('property xilinx { timing_report = on };\n' + DESIGN5)
        out = run(['cupl', '-jx', 'paths5.pld'], work)
        assert 'paths5.jed written' in out, out[-2000:]
        checks += compare('XC9572, default grade', parse((work / 'paths5.fit').read_text()), expected5(7))
        for grade in (7, 10, 15):
            run(['xc95fit', 'paths5.pla', '-str', 'tPD', str(grade)], work)
            fit = (work / 'paths5.fit').read_text()
            assert 'xc9572, speed grade -%d' % grade in fit, fit
            checks += compare('XC9572 -%d' % grade, parse(fit), expected5(grade))
        shutil.copy(ROOT / 'xc95fit' / 'xc9500.cfg', work)
        run(['xc95fit', '-config', 'xc9500.cfg', '-o', 'xc9500.jed'], work)
        out = run(['xc95fit', '-timing', 'xc9500.jed'], work)
        d = SPEED5[15]
        lp = d['IMUX'] + d['LP'] + d['COMB']
        checks += compare('-timing xc9500', parse(out),
                          {('FB2_1', 'tPD'): lp + d['SLOW'],
                           ('FB2_4', 'tPD'): lp + d['UIM'] + d['LP'] + d['COMB'] + d['SLOW'],
                           ('FB2_6', 'tCO'): d['FCLK'] + d['CLK_Q'] + d['SLOW'],
                           ('FB2_5', 'tCO'): d['FCLK'] + d['CLK_Q'] + d['SLOW'],
                           ('P9', 'period'): max(d['CLK_Q'] + d['FBK'] + d['LP'] + d['SU'], 2 * d['W'])})

        # the XC9500 interconnect: a wired AND, an enable on it
        regs = ['q%d' % i for i in range(40)]
        (work / 'wand5.pld').write_text(
            'Name wand5; Device xc9572pc84;\nproperty xilinx { timing_report = on };\n'
            'pin = clk; pin = ld; pin = [d0..d3]; pin = y;\npinnode = [q0..q39];\n[q0..q39].ck = clk;\n' +
            ''.join('q%d.d = ld & d%d # !ld & q%d;\n' % (i, i % 4, i) for i in range(40)) +
            'y = %s;\n' % ' & '.join(regs))
        out = run(['cupl', '-jx', 'wand5.pld'], work)
        assert 'wand5.jed written' in out, out[-2000:]
        (work / 'gated5.pld').write_text(
            'Name gated5; Device xc9572pc84;\nproperty xilinx { timing_report = on };\n'
            'pin = [a0..a3]; pin = [e0..e5]; pin = [x0..x3]; pin = [y0..y3];\npinnode = n;\n'
            'n = a0 $ a1 $ a2 $ a3;\nn.oe = e0 & e1 & e2 & e3 & e4 & e5;\n' +
            ''.join('y%d = n & x%d;\n' % (i, i) for i in range(4)))
        out = run(['cupl', '-jx', 'gated5.pld'], work)
        assert 'gated5.jed written' in out, out[-2000:]
        for grade in (7, 10, 15):
            d = SPEED5[grade]
            level = d['UIM'] + d['HP'] + d['COMB']
            reg = d['FCLK'] + d['CLK_Q']
            run(['xc95fit', 'wand5.pla', '-str', 'tPD', str(grade)], work)
            fit = (work / 'wand5.fit').read_text()
            assert 'Wired ANDs on the interconnect: 1,' in fit, fit
            checks += compare('wired AND -%d' % grade, parse(fit), {('y', 'tCO'): reg + level + d['FAST']})
            run(['xc95fit', 'wand5.pla', '-str', 'tPD', str(grade), '-nouim'], work)
            checks += compare('two levels -%d' % grade, parse((work / 'wand5.fit').read_text()),
                              {('y', 'tCO'): reg + 2 * level + d['FAST']})
            run(['xc95fit', 'gated5.pla', '-str', 'tPD', str(grade), '-optimize', 'density'], work)
            fit = (work / 'gated5.fit').read_text()
            assert 'Nodes whose output enable gates the interconnect: 1' in fit, fit
            enable = d['IMUX'] + d['PT_OE'] + level + d['FAST']
            checks += compare('enable on the interconnect -%d' % grade, parse(fit),
                              {('y%d' % i, 'tPD'): enable for i in range(4)})

        # set/reset terms on every 5 V part and grade
        for part, grades in SR5.items():
            (work / 'sr5.cfg').write_text(SR5_CFG.format(part=part))
            run(['xc95fit', '-config', 'sr5.cfg', '-o', 'sr5.jed'], work)
            for grade, (hp, lp) in grades.items():
                out = run(['xc95fit', '-timing', 'sr5.jed', '-str', 'tPD', str(grade)], work)
                assert '%s, speed grade -%d' % (part.split('-')[0], grade) in out, out
                checks += compare('set/reset terms %s -%d' % (part, grade), parse(out),
                                  {('FB2_2', 'tAO'): hp, ('FB2_5', 'tAO'): lp})
    print('xc95fit timing: %d delays checked' % checks)


if __name__ == '__main__':
    main()
