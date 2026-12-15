#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compile ABEL-HDL modules and prove their fuse maps equivalent to CUPL
designs written for the same behaviour; check the front end's messages."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

HEADER = ('Name {name}; PartNo 00; Date 01/01/26; Revision 01; Designer t; '
          'Company t; Assembly t; Location t;\nDevice {device};\n')

# (name, device, ABEL-HDL source, equivalent CUPL body)
CASES = [
    ('polarity', 'g22v10', r'''
module polarity
title 'active-low declarations, buffer and invert, feedback'
clk, a, b, r pin 1, 2, 3, 4;
!q1 pin 23 istype 'reg';
!q2 pin 22 istype 'reg_d,buffer';
q3 pin 21 istype 'reg,buffer';
q4 pin 20 istype 'reg,invert';
!q5 pin 19 istype 'reg,buffer';
y1, y2, y3, y4 pin 18, 17, 16, 15 istype 'com';
!y5 pin 14 istype 'com';
equations
[q1,q2,q3,q4,q5].clk = clk;
q1 := a;
q2.D = a;          " the register itself: the active-low name does not apply
q3 := a; q3.ACLR = r;
q4 := a & b; q4.CLR = b;
q5 := b;
y1 = q1.FB & b;
y2 = q2.Q & b;
y3 = q2.FB & b;
y4 = q2 & b;
y5 = a # b;
end polarity
''', r'''
PIN 1 = clk; PIN 2 = a; PIN 3 = b; PIN 4 = r;
PIN 23 = q1; PIN 22 = q2; PIN 21 = q3; PIN 20 = !q4; PIN 19 = q5;
PIN 18 = y1; PIN 17 = y2; PIN 16 = y3; PIN 15 = y4; PIN 14 = y5;
q1.d = !a;
q2.d = a;
q3.d = a; q3.ar = r;
q4.d = !a # !b; q4.sp = b;
q5.d = !b;
[q1,q2,q4,q5].ar = r;
[q1,q2,q3,q5].sp = b;
y1 = !q1 & b;
y2 = !q2 & b;
y3 = !q2 & b;
y4 = !q2 & b;
y5 = !a & !b;
'''),
    # every register shares the 22V10's reset and preset: the CUPL design
    # spells that out, the ABEL module leaves it to the compiler
    ('counter', 'g16v8', r'''
module counter
clk, rst, up, a, b pin 1, 2, 3, 4, 5;
q3..q0 pin 17..14 istype 'reg';
match pin 19 istype 'com';
odd pin 18;
cnt = [q3..q0];
equations
when rst then cnt := 0;
else when up then cnt := cnt + 1;
else cnt := cnt - 1;
match = cnt == [a, b, 1, 0];
odd = q0 & !rst;
odd.oe = a;
end counter
''', r'''
PIN 1 = clk; PIN 2 = rst; PIN 3 = up; PIN 4 = a; PIN 5 = b;
PIN [17..14] = [q3..q0];
PIN 19 = match; PIN 18 = odd;
FIELD cnt = [q3..q0];
q0.d = !rst & !q0;
q1.d = !rst & (up & (q1 $ q0) # !up & !(q1 $ q0));
q2.d = !rst & (up & (q2 $ (q1 & q0)) # !up & (q2 $ (!q1 & !q0)));
q3.d = !rst & (up & (q3 $ (q2 & q1 & q0)) # !up & (q3 $ (!q2 & !q1 & !q0)));
match = !(q3 $ a) & !(q2 $ b) & q1 & !q0;
odd = q0 & !rst;
odd.oe = a;
'''),
    ('macrocell', 'f1504plcc44', r'''
module macrocell
clk pin 43;
a, b, c, en pin 4, 5, 6, 8;
q1, q2 pin 9, 11 istype 'reg';
!q3 pin 12 istype 'reg';
t pin 14 istype 'reg_t';
y pin 16 istype 'com';
z pin 17 istype 'com';
n node istype 'reg';
equations
[q1, q2, q3, t, n].clk = clk;
q1 := a & b;
q1.AR = c;
q2 := q2.fb $ a;
q2.AP = c;
q2.CE = en;
q3 := a # b;
q3.oe = en;
t.T = a;
n := !n & b;
y = n # q1.pin;
z = q3.q & c;
end macrocell
''', r'''
PIN 43 = clk;
PIN 4 = a; PIN 5 = b; PIN 6 = c; PIN 8 = en;
PIN 9 = q1; PIN 11 = q2; PIN 12 = q3; PIN 14 = t; PIN 16 = y; PIN 17 = z;
PINNODE = n;
q1.d = a & b; q1.ck = clk; q1.ar = c;
q2.d = q2 $ a; q2.ck = clk; q2.ap = c; q2.ce = en;
q3.d = !a & !b; q3.ck = clk; q3.oe = en;
t.t = a; t.ck = clk;
n.d = !n & b; n.ck = clk;
y = n # q1.io;
z = !q3 & c;
'''),
    ('sets', 'g22v10', r'''
module sets
a3..a0 pin 2..5;
s1, s0 pin 6, 7;
y7..y0 pin 23..16 istype 'com';
A = [a3..a0];
Y = [y7..y0];
@radix 16;
M = 0C;
equations
Y[7..6] = A[3..2] & ^b10;
[y5, y4] = [s1, s0] == 2;
when [s1, s0] == 1 then [y3, y2, y1, y0] = A $ M;
else [y3..y0] = A + 1;
end sets
''', r'''
PIN 2 = a3; PIN 3 = a2; PIN 4 = a1; PIN 5 = a0;
PIN 6 = s1; PIN 7 = s0;
PIN [23..16] = [y7..y0];
y7 = a3;
y6 = 'b'0;
y5 = s1 & !s0;
y4 = s1 & !s0;
sel = !s1 & s0;
y3 = sel & !a3 # !sel & (a3 $ (a2 & a1 & a0));
y2 = sel & !a2 # !sel & (a2 $ (a1 & a0));
y1 = sel & a1 # !sel & (a1 $ a0);
y0 = sel & a0 # !sel & !a0;
'''),
]

# (ABEL-HDL source, device or None, expected message)
ERRORS = [
    ('module e\na pin 2;\ny pin 23;\nequations\ny = a & b;\nend\n', 'g22v10',
     'e.abl:5: error: b is not declared'),
    ('module e\na, b pin 2, 3;\ny1, y0 pin 23, 22;\nequations\n[y1, y0] = [a, b, a];\nend\n',
     'g22v10', 'e.abl:5: error: 2 signals on the left, 3 elements on the right'),
    ('module e\na pin 2;\ny pin 23;\nequations\ny = a;\nend\n', None, 'error: no device'),
    ('module e\na pin 2;\ny pin;\nequations\ny = a;\nend\n', 'g22v10',
     'e.abl:3: error: y needs a pin number on this device'),
    ('module e\nclk, a pin 1, 2;\nq pin 23 istype \'reg\';\nequations\nq.D := a;\nend\n',
     'g22v10', 'e.abl:5: error: use = (not :=) with the dot extension .d'),
    ('module e\nclk, a, r pin 1, 2, 3;\n!q pin 23 istype \'reg,buffer\';\nequations\n'
     'q := a;\nq.clk = clk;\nq.ACLR = r;\nend\n', 'g22v10',
     'error: q: this device has no asynchronous preset of the register'),
    ('module e\nclk, a pin 1, 2;\nq pin 23 istype \'reg\';\nequations\nq := a;\nq.clk = a;\nend\n',
     'g22v10', 'error: q.clk: the registers of this device are clocked by pin 1'),
    ('module e\ndevice \'P22V10\';\na pin 2;\ny pin 23;\nequations\ny = a\nend\n', None,
     "e.abl:7: error: ';' expected, found 'end'"),
]


def run(args, cwd):
    result = subprocess.run([str(a) for a in args], cwd=cwd, capture_output=True,
                            text=True, timeout=90)
    return result.returncode, result.stdout + result.stderr


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bin', required=True, type=Path)
    parser.add_argument('--library', required=True, type=Path)
    args = parser.parse_args()
    suffix = '.exe' if os.name == 'nt' else ''
    cupl = args.bin.resolve() / ('cupl' + suffix)
    jedcompare = args.bin.resolve() / ('jedcompare' + suffix)
    library = args.library.resolve()
    failures = 0
    with tempfile.TemporaryDirectory(prefix='lincupl abel ') as directory:
        root = Path(directory)
        for name, device, abel, body in CASES:
            work = root / name
            work.mkdir()
            source = work / (name + '.abl')
            source.write_text(abel.lstrip())
            # a CUPL source of the same name is left alone
            sentinel = work / (name + '.pld')
            sentinel.write_text('/* unrelated */\n')
            rc, out = run([cupl, '-j', '-u', library, device, source], work)
            if rc != 0 or not (work / (name + '.jed')).is_file():
                print(f'{name}: ABEL-HDL compile failed\n{out[-4000:]}')
                failures += 1
                continue
            if sentinel.read_text() != '/* unrelated */\n' or not (work / (name + '.synth')).is_file():
                print(f'{name}: the .pld was changed or no .synth was written')
                failures += 1
            ref = work / 'ref'
            ref.mkdir()
            (ref / 'expect.pld').write_text(HEADER.format(name='expect', device=device) + body)
            rc, out = run([cupl, '-j', '-u', library, ref / 'expect.pld'], ref)
            if rc != 0:
                print(f'{name}: the CUPL design does not compile\n{out[-4000:]}')
                failures += 1
                continue
            rc, out = run([jedcompare, '-u', library, '-d', device, '--sequential',
                           work / (name + '.jed'), ref / 'expect.jed'], work)
            if rc != 0:
                print(f'{name}: not equivalent\n{out[-4000:]}\n'
                      + (work / (name + '.synth')).read_text())
                failures += 1
            else:
                print(f'{name}: {out.strip().splitlines()[-1]}')
        for index, (abel, device, expected) in enumerate(ERRORS):
            work = root / f'error{index}'
            work.mkdir()
            (work / 'e.abl').write_text(abel)
            command = [cupl, '-j', '-u', library] + ([device] if device else []) + ['e.abl']
            rc, out = run(command, work)
            if rc == 0 or expected not in out or (work / 'e.jed').exists():
                print(f'error case {index}: expected "{expected}"\n{out[-2000:]}')
                failures += 1
    if failures:
        print(f'{failures} failure(s)')
        return 1
    print('all ABEL-HDL cases passed')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
