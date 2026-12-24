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

# an adder and a comparator with @carry 2 (case 'carry', check_carry())
CARRY_ABEL = r'''
module carry
clk, ld pin 5, 1;
a2..a0 pin 2, 3, 4;
b2..b0 pin 6, 7, 8;
s3..s0 pin 11, 12, 13, 14 istype 'reg';
lt pin 18 istype 'com';
S = [s3..s0]; A = [0, a2..a0]; B = [0, b2..b0];
@carry 2;
equations
S.clk = clk;
when ld then S := A; else S := S + B;
lt = S < A;
end
'''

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
    # = on a signal declared registered is its next state
    ('regeq', 'g22v10', r'''
module regeq
clk, a, b pin 1, 2, 3;
q1, q2 pin 23, 22 istype 'reg';
equations
[q1, q2].clk = clk;
q1 = a & b;
q2 = a # q2;
end
''', r'''
PIN 1 = clk; PIN 2 = a; PIN 3 = b; PIN 23 = q1; PIN 22 = q2;
q1.d = a & b;
q2.d = a # q2;
'''),
    # nodes 25 and 26 of the 22V10 are its global reset and preset terms
    ('globals', 'g22v10', r'''
module globals
clk, a, r, s pin 1, 2, 3, 4;
q1, q2 pin 23, 22 istype 'reg';
!q3 pin 21 istype 'reg';
reset, preset node 25, 26;
equations
[q1, q2, q3].clk = clk;
q1 := a; q2 := !a; q3 := a;
reset = r;
preset = s & !r;
end
''', r'''
PIN 1 = clk; PIN 2 = a; PIN 3 = r; PIN 4 = s;
PIN 23 = q1; PIN 22 = q2; PIN 21 = q3;
q1.d = a; q2.d = !a; q3.d = !a;
q1.ar = r; q2.ar = r; q3.ar = r;
q1.sp = s & !r; q2.sp = s & !r; q3.sp = s & !r;
'''),
    # PALs of fixed polarity: the outputs are inverted at the pin
    ('palr', 'p16r4', r'''
module palr
clk, a, b pin 1, 2, 3;
q1, q0 pin 14, 15 istype 'reg';
!y1 pin 19;
y2 pin 18;
equations
[q1, q0].clk = clk;
[q1, q0] := [q0, a];
y1 = a & b;
y2 = a # q1;
end
''', r'''
PIN 1 = clk; PIN 2 = a; PIN 3 = b;
PIN 14 = q1; PIN 15 = q0; PIN 19 = !y1; PIN 18 = y2;
q1.d = q0; q0.d = a;
y1 = a & b;
y2 = a # q1;
'''),
    # the 22V10 in PLCC: the global reset and preset are nodes 29 and 30
    ('globals_lcc', 'g22v10lcc', r'''
module globals_lcc
clk, a, r, s pin 2, 3, 4, 5;
q1, q2 pin 27, 26 istype 'reg';
reset, preset node 29, 30;
equations
[q1, q2].clk = clk;
q1 := a; q2 := !a;
reset = r;
preset = s & !r;
end
''', r'''
PIN 2 = clk; PIN 3 = a; PIN 4 = r; PIN 5 = s;
PIN 27 = q1; PIN 26 = q2;
q1.d = a; q2.d = !a;
q1.ar = r; q2.ar = r;
q1.sp = s & !r; q2.sp = s & !r;
'''),
    # ATV750: product term clocks and resets, the buried register of pin
    # 23 is node 35 (CUPL node 34), .PR is the synchronous preset
    ('v750', 'v750', r'''
module v750
clk, a, b, r, s pin 1, 2, 3, 4, 5;
!y pin 23 istype 'com';
q pin 22 istype 'reg';
bq node 35 istype 'reg';
equations
q.clk = clk;
bq.clk = clk & a;
q := a & bq; q.re = r;
bq := b # q;
[q, bq].pr = s;
y = a $ b;
end
''', r'''
PIN 1 = clk; PIN 2 = a; PIN 3 = b; PIN 4 = r; PIN 5 = s;
PIN 23 = !y; PIN 22 = q; PINNODE 34 = bq;
y = a $ b;
q.d = a & bq; q.ck = clk; q.ar = r; q.sp = s;
bq.d = b # q; bq.ck = clk & a; bq.sp = s;
'''),
    # ATV2500: the registers of pin 4 are nodes 217 (CUPL 65) and 41
    ('v2500', 'v2500', r'''
module v2500
clk, a, b, r pin 1, 2, 3, 17;
y pin 4 istype 'com';
q1 node 217 istype 'reg';
q2 node 41 istype 'reg';
z pin 5 istype 'reg';
equations
[q1, q2, z].clk = clk;
q1 := a;
q2 := q1 & b;
z := q2; z.ar = r;
y = q1 $ q2;
end
''', r'''
PIN 1 = clk; PIN 2 = a; PIN 3 = b; PIN 17 = r;
PIN 4 = y; PINNODE 65 = q1; PINNODE 41 = q2; PIN 5 = z;
q1.d = a; q1.ck = clk;
q2.d = q1 & b; q2.ck = clk;
z.d = q2; z.ck = clk; z.ar = r;
y = q1 $ q2;
'''),
    # PAL20RA10: product term clock, reset, preset and enable; the enable
    # pin 13 acts on every output
    ('ra10', 'p20ra10', r'''
module ra10
c, a, b, r, s, oe pin 2, 3, 4, 5, 6, 13;
q pin 23 istype 'reg';
y pin 22 istype 'com';
equations
q.clk = c & a;
q := b; q.ar = r; q.ap = s & !r;
q.oe = !oe & a;
y = a & b; y.oe = !oe;
end
''', r'''
PIN 2 = c; PIN 3 = a; PIN 4 = b; PIN 5 = r; PIN 6 = s; PIN 13 = oe;
PIN 23 = q; PIN 22 = y;
q.d = b; q.ck = c & a; q.ar = r; q.ap = s & !r; q.oe = a;
y = a & b;
'''),
    # XOR PAL: the outputs invert the macrocell, so the macrocell holds
    # the complement; an operand of the XOR is complemented instead of it
    ('xorpal', 'p20x8', r'''
module xorpal
clk, a, b, c, oe pin 1, 2, 3, 4, 13;
q pin 17 istype 'reg';
y pin 14 istype 'com';
equations
q.clk = clk;
q := (a & b) $ (q & c);
y = a # b;
end
''', r'''
PIN 1 = clk; PIN 2 = a; PIN 3 = b; PIN 4 = c; PIN 13 = oe;
PIN 17 = !q; PIN 14 = !y;
q.d = (a & b) $ (q # !c);
y = !a & !b;
'''),
    # PLS153: programmable polarity and an enable term on every output
    ('f153', 'f153', r'''
module f153
a, b, c pin 1, 2, 3;
!y pin 19;
z pin 18;
equations
y = a & b # c;
z = a $ b; z.oe = c;
end
''', r'''
PIN 1 = a; PIN 2 = b; PIN 3 = c;
PIN 19 = !y; PIN 18 = z;
y = a & b # c;
z = a $ b; z.oe = c;
'''),
    # the CPLD families with their own fitters
    ('xc95', 'xc9536pc44', r'''
module xc95
clk, a, b pin 5, 1, 2;
q1, q0 pin 11, 12 istype 'reg';
t0 pin 13 istype 'reg_t';
y pin 14;
equations
[q1, q0, t0].clk = clk;
[q1, q0] := [q0, a];
t0.t = a & b;
q1.ar = b & !a;
y = q1 $ t0;
y.oe = a;
end
''', r'''
PIN 5 = clk; PIN 1 = a; PIN 2 = b; PIN 11 = q1; PIN 12 = q0; PIN 13 = t0; PIN 14 = y;
q1.d = q0; q0.d = a; q1.ck = clk; q0.ck = clk; t0.ck = clk; t0.t = a & b; q1.ar = b & !a;
y = q1 $ t0; y.oe = a;
'''),
    ('lc4k', 'lc4032v-tq44', r'''
module lc4k
clk, a, b pin;
q1, q0 pin istype 'reg';
t0 pin istype 'reg_t';
y pin;
equations
[q1, q0, t0].clk = clk;
[q1, q0] := [q0, a];
t0.t = a & b;
q1.ar = b & !a;
y = q1 $ t0;
y.oe = a;
end
''', r'''
PIN = clk; PIN = a; PIN = b; PIN = q1; PIN = q0; PIN = t0; PIN = y;
q1.d = q0; q0.d = a; q1.ck = clk; q0.ck = clk; t0.ck = clk; t0.t = a & b; q1.ar = b & !a;
y = q1 $ t0; y.oe = a;
'''),
    # macros and the text directives
    ('macros', 'g22v10', r'''
module macros flag '-r3'
@const N = 3;
M = 2;
clk, a, b, c pin 1, 2, 3, 4;
q0..q2 pin 23, 22, 21 istype 'reg';
y0..y2 pin 20, 19, 18 istype 'com';
Q = [q2..q0];
both macro (x, y) { (?x & ?y) };
equations
Q.clk = clk;
@if N == 3 { Q := Q + 1; }
@if N == 4 { Q := 0; }
@ifdef both { y0 = both(a, b); }
@ifndef both { y0 = 0; }
@irp s (y1) { ?s = a $ c; }
@expr {y} N - 1; = a $ c;
@const K = 0;
@repeat M { @const K = K + 1; }
@if K == 2 { y2.oe = b; }
end
''', r'''
PIN 1 = clk; PIN 2 = a; PIN 3 = b; PIN 4 = c;
PIN 23 = q0; PIN 22 = q1; PIN 21 = q2;
PIN 20 = y0; PIN 19 = y1; PIN 18 = y2;
q0.d = !q0; q1.d = q1 $ q0; q2.d = q2 $ (q1 & q0);
y0 = a & b; y1 = a $ c; y2 = a $ c; y2.oe = b;
'''),
    # an active-low output takes its unlisted rows as 0 at the pin
    ('tables', 'g22v10', r'''
module tables
clk, a, b, c pin 1, 2, 3, 4;
y1 pin 23 istype 'com';
!y2 pin 22 istype 'com';
q1, q0 pin 21, 20 istype 'reg';
X = .X.;
equations
[q1, q0].clk = clk;
truth_table ([a, b] -> [y1, y2])
  [0, 0] -> [1, 1];
  [1, 1] -> [0, 0];
  [1, 0] -> [X, 1];
truth_table ([a, b, c] :> [q1, q0])
  [0, X, 0] :> [0, 1];
  [1, 0, X] :> 3;
  [1, 1, 1] :> 2;
end tables
''', r'''
PIN 1 = clk; PIN 2 = a; PIN 3 = b; PIN 4 = c;
PIN 23 = y1; PIN 22 = y2; PIN 21 = q1; PIN 20 = q0;
y1 = !a & !b;
y2 = a & b;
q1.d = a & !b # a & b & c;
q0.d = !a & !c # a & !b;
'''),
    # unmet transitions clear the pins of D registers and keep JK
    # registers; case items are taken in order
    ('diagram', 'g22v10', r'''
module diagram
clk, a, b, c pin 1, 2, 3, 4;
s1, s0 pin 23, 22 istype 'reg,invert';
!j1, j0 pin 21, 20 istype 'reg_jk,buffer';
y pin 19 istype 'com';
z pin 18 istype 'reg';
S = [s1, s0]; J = [j1, j0];
equations
[s1, s0, j1, j0, z].clk = clk;
state_diagram S
  state 0: y = a; if a then 1;
  state 1: if b then 2 with z := 1;
  state 2: goto 3;
  state 3: if c then 0;
state_diagram J
  state 0: if a then 1;
  state 1: case b: 2; c: 3; endcase;
  state 2: goto 3;
  state 3: if c then 0;
end diagram
''', r'''
PIN 1 = clk; PIN 2 = a; PIN 3 = b; PIN 4 = c;
PIN 23 = !qs1; PIN 22 = !qs0; PIN 21 = pj1; PIN 20 = pj0;
PIN 19 = y; PIN 18 = z;
qs1.d = qs1 & qs0 # !qs1 & !qs0 # qs1 & !qs0 & !b;
qs0.d = !qs0 # qs1 & !a;
y = qs1 & qs0 & a;
z.d = qs1 & !qs0 & b;
pj1.d = pj1 & !pj0 # pj1 & pj0 & !b & !c # !pj1 & pj0 & c;
pj0.d = pj1 & !pj0 & a # pj1 & pj0 & !b # !pj1 & !pj0 # !pj1 & pj0 & !c;
'''),
    # a header may name !s: its values are those of !s
    ('negated', 'g22v10', r'''
module negated
clk, a, b pin 1, 2, 3;
!r pin 23 istype 'reg';
s pin 22 istype 'reg';
!t1, t0 pin 21, 20 istype 'reg';
!y pin 19 istype 'com';
z pin 18 istype 'com';
equations
[r, s, t1, t0].clk = clk;
state_diagram !r
  state 1: if a then 0;
  state 0: if b then 1 else 0;
state_diagram !s
  state 1: if a then 0 else 1;
  state 0: goto 1;
state_diagram [!t1, t0]
  state 0: if a then 1;
  state 1: if b then 2 else 3;
  state 2: goto 0;
  state 3: if a & b then 0;
truth_table ([a, b] -> [!y, !z])
  [0, 0] -> [1, 0];
  [0, 1] -> [0, 1];
  [1, 1] -> [1, 1];
end
''', r'''
PIN 1 = clk; PIN 2 = a; PIN 3 = b;
PIN 23 = r; PIN 22 = s; PIN 21 = t1; PIN 20 = t0;
PIN 19 = y; PIN 18 = z;
r.d = !r & b;
s.d = !s & a;
t1.d = !t1 & t0;
t0.d = !t1 & !t0 & a # !t1 & t0 & !b;
y = !a & !b # a & b;
z = !a & !b;
'''),
    # functional blocks: inputs wired, one left to its default, outputs
    # that become the registers of the pins they drive, an interconnect
    # between two instances, and a block that uses another block
    ('hierarchy', 'g22v10', r'''
module hierarchy
clk, rst, a, b pin 1, 2, 3, 4;
q3..q0 pin 23..20 istype 'reg';
y, z pin 19, 18 istype 'com';
cnt4 interface (clk, rst, en=1 -> q3..q0);
cmp2 interface ([x1, x0], [w1, w0] -> eq);
c1 functional_block cnt4;
e1, e2 functional_block cmp2;
equations
c1.[clk, rst] = [clk, rst];
[q3..q0] = c1.[q3..q0];
e1.[x1, x0] = c1.[q1, q0];
e1.[w1, w0] = [a, b];
y = e1.eq;
e2.[x1..x0] = [c1.q3..c1.q2];
e2.[w1, w0] = [b, a & y];
z = e2.eq;
end hierarchy

module cnt4
interface (clk, rst, en=1 -> q3..q0);
clk, rst, en pin 1, 2, 3;
q3..q0 pin 14..17 istype 'reg';
Q = [q3..q0];
equations
Q.clk = clk;
when rst then Q := 0;
else when en then Q := Q + 1;
else Q := Q;
test_vectors ([clk, rst] -> Q)
 [.c., 1] -> 0;
end cnt4

module cmp2
x1, x0, w1, w0 pin 1, 2, 3, 4;
eq pin 15 istype 'com';
bit interface (u, v -> e);
b1, b0 functional_block bit;
equations
b1.[u, v] = [x1, w1];
b0.[u, v] = [x0, w0];
eq = b1.e & b0.e;
end

module bit
u, v pin 1, 2;
e pin 19 istype 'com';
equations
e = !(u $ v);
end
''', r'''
PIN 1 = clk; PIN 2 = rst; PIN 3 = a; PIN 4 = b;
PIN [23..20] = [q3..q0]; PIN 19 = y; PIN 18 = z;
q3.d = !rst & (q3 $ (q2 & q1 & q0));
q2.d = !rst & (q2 $ (q1 & q0));
q1.d = !rst & (q1 $ q0);
q0.d = !rst & !q0;
y = !(q1 $ a) & !(q0 $ b);
z = !(q3 $ b) & !(q2 $ (a & y));
'''),
    # symbolic states: the first state is 0 and the register buried;
    # async_reset and sync_reset name a state
    ('symbolic', 'f1504plcc44', r'''
module symbolic
clk, go, ar, sr pin 43, 4, 5, 6;
busy pin 8 istype 'com';
sreg state_register;
idle, run, done state;
equations
sreg.clk = clk;
state_diagram sreg
  async_reset idle: ar;
  state idle: if go then run;
  state run: busy = 1; goto done;
  state done: busy = 1; if !go then idle else done;
  sync_reset done: sr;
end
''', r'''
PIN 43 = clk; PIN 4 = go; PIN 5 = ar; PIN 6 = sr;
PIN 8 = busy;
PINNODE = s1; PINNODE = s0;
s1.d = sr # !s1 & s0 # s1 & !s0 & go;
s0.d = !sr & !s1 & !s0 & go;
s1.ck = clk; s0.ck = clk;
s1.ar = ar; s0.ar = ar;
busy = !s1 & s0 # s1 & !s0;
'''),
    # @setsize counts the elements of a set; xor_factors are read and
    # do not change the logic
    ('setsize', 'g22v10', r'''
module setsize
a7..a0 pin 2..9;
y3..y0 pin 23..20 istype 'com';
z pin 19 istype 'com,xor';
A = [a7..a0];
high macro (s) {?s[@setsize(?s);-1..@setsize(?s);/2]};
xor_factors
z = a0 & a1;
equations
[y3..y0] = high(A);
z = (@setsize [a1, a0, [a3..a2], A[7..5]]; == 7) & (a0 $ a1);
end
''', r'''
PIN [2..9] = [a7..a0];
PIN [23..20] = [y3..y0]; PIN 19 = z;
[y3..y0] = [a7..a4];
z = a0 $ a1;
'''),
    # a row [5] is the number 5 over the whole input set, not one bit
    ('lone', 'g22v10', r'''
module lone
d3, d2, d1, d0 pin 2, 3, 4, 5;
y2..y0 pin 23, 22, 21 istype 'com';
D = [d3..d0];
truth_table ([D] -> [y2..y0])
  [ 0] -> [0, 0, 1];
  [ 5] -> [1, 0, 0];
  [ 6] -> [0, 1, 0];
  [12] -> [1, 1, 1];
end
''', r'''
PIN 2 = d3; PIN 3 = d2; PIN 4 = d1; PIN 5 = d0;
PIN 23 = y2; PIN 22 = y1; PIN 21 = y0;
y2 = !d3 & d2 & !d1 & d0 # d3 & d2 & !d1 & !d0;
y1 = !d3 & d2 & d1 & !d0 # d3 & d2 & !d1 & !d0;
y0 = !d3 & !d2 & !d1 & !d0 # d3 & d2 & !d1 & !d0;
'''),
    # @carry 2: the carries of the adder and the comparator after every
    # two bits are nodes of their own (check_carry() looks for them)
    ('carry', 'xc9536pc44', CARRY_ABEL, r'''
PIN 5 = clk; PIN 1 = ld;
PIN [2..4] = [a2..a0]; PIN [6..8] = [b2..b0];
PIN [11..14] = [s3..s0]; PIN 18 = lt;
c1 = s0 & b0;
c2 = s1 & b1 # (s1 $ b1) & c1;
c3 = s2 & b2 # (s2 $ b2) & c2;
s0.d = !ld & (s0 $ b0) # ld & a0;
s1.d = !ld & (s1 $ b1 $ c1) # ld & a1;
s2.d = !ld & (s2 $ b2 $ c2) # ld & a2;
s3.d = !ld & (s3 $ c3);
[s3..s0].ck = clk;
l0 = !s0 & a0;
l1 = !s1 & a1 # !(s1 $ a1) & l0;
l2 = !s2 & a2 # !(s2 $ a2) & l1;
lt = !s3 & l2;
'''),
]

# (ABEL-HDL source, device or None, expected message)
ERRORS = [
    ('module e\na, b pin 2, 3;\npa node 24;\ny pin 19;\nequations\npa = a;\ny = b;\nend\n',
     'f159', 'error: pa: node 24 of this device is not supported'),
    ('module e\nclk, a pin 1, 2;\nq node 40 istype \'reg\';\ny pin 23;\nequations\n'
     'q.clk = clk;\nq := a;\ny = q;\nend\n', 'v750',
     'error: q: node 40 is not a buried register of this device'),
    ('module e\na pin 2;\ny pin 23;\nequations\ny = a & b;\nend\n', 'g22v10',
     'e.abl:5: error: b is not declared'),
    ('module e\na, b pin 2, 3;\ny1, y0 pin 23, 22;\nequations\n[y1, y0] = [a, b, a];\nend\n',
     'g22v10', 'e.abl:5: error: 2 signals on the left, 3 elements on the right'),
    ('module e\na pin 2;\ny pin 23;\nequations\ny = a;\nend\n', None, 'error: no device'),
    ('module e\na pin 2;\ny pin;\nequations\ny = a;\nend\n', 'g22v10',
     'e.abl:3: error: y needs a pin number on this device (only fitted devices place pins '
     'and nodes)'),
    ('module e\nclk, a pin 1, 2;\nq pin 23 istype \'reg\';\nequations\nq.oe := a;\nend\n',
     'g22v10', 'e.abl:5: error: use = (not :=) with the dot extension .oe'),
    ('module e\nclk, a, r pin 1, 2, 3;\n!q pin 23 istype \'reg,buffer\';\nequations\n'
     'q := a;\nq.clk = clk;\nq.ACLR = r;\nend\n', 'g22v10',
     'error: q: this device has no asynchronous preset of the register'),
    ('module e\nclk, a pin 1, 2;\nq pin 23 istype \'reg\';\nequations\nq := a;\nq.clk = a;\nend\n',
     'g22v10', 'error: q.clk: the registers of this device are clocked by pin 1'),
    ('module e\nclk, a pin 1, 2;\nq1, q0 pin 23, 22 istype \'reg\';\nequations\n'
     '[q1, q0].clk = clk;\nstate_diagram [q1, q0]\nstate 0: goto [1, 0, 1];\nend\n', 'g22v10',
     'e.abl:7: error: 2 outputs, but a value of 3 elements'),
    ('module e\ndevice \'P22V10\';\na pin 2;\ny pin 23;\nequations\ny = a\nend\n', None,
     "e.abl:7: error: ';' expected, found 'end'"),
    ('module e\na pin 2;\ny pin 23;\nx functional_block nothere;\nequations\ny = a;\nend\n',
     'g22v10', 'e.abl:4: error: the module nothere of the functional block x is not found'),
    ('module e\na pin 2;\ny pin 23;\nx functional_block e;\nequations\ny = a;\nend\n',
     'g22v10', 'e.abl:4: error: the module e contains itself'),
    ('module e\na pin 2;\ny pin 23;\nx functional_block f;\nequations\ny = x.v;\nend\n'
     'module f\nu pin 1;\nv pin 2;\nequations\nv = u;\nend\n',
     'g22v10', 'error: x/u, a pin of a functional block, is used but nothing drives it'),
    ('module e\na pin 2;\ny pin 23;\ns0 state;\nequations\ny = a;\nend\n', 'g22v10',
     'e.abl:4: error: symbolic states need a state_register declaration before them'),
    ('module e\na pin 2;\ny pin 3 istype \'com\';\nfuses\n3552 = 1;\nequations\ny = a;\nend\n',
     'f1502plcc44', 'e.abl:4: error: the fitter writes the fuse map of f1502plcc44'),
    ('module e\na, b pin 2, 3;\ny pin 23;\n@carry 200;\nequations\ny = a & b;\nend\n', 'g22v10',
     'e.abl:4: error: @carry needs a number of bits from 0 to 128'),
]


# registers that power up unknown start from the same unknown values
PRELOAD = {'palr': 'R14=s1,R15=s2,R16=0,R17=0'}

# Test vectors become <name>.si; its values are those of the CUPL
# variables (active-low names and inverted registers flip them). A set
# in the header takes a number, a set, or its elements one by one.
VECTORS_ABEL = r"""
module vec
clk, a, b, !c, oe pin 1, 2, 3, 4, 5;
!y1 pin 23 istype 'com';
y2 pin 22 istype 'com';
!q1 pin 21 istype 'reg';
q2 pin 20 istype 'reg,invert';
y3 pin 19 istype 'com';
Q = [q1, q2];
X, C, Z = .X., .C., .Z.;
equations
Q.clk = clk;
y1 = a & c;
y2 = a # b;
q1 := a $ c;
q2 := b & !q2;
y3 = a; y3.oe = oe;
test_vectors ([clk, a, b, c, oe] -> [y1, !y2, Q, y3])
 [0, 0, 0, 0, 0] -> [0, 1, X, Z];
 [C, 1, 0, 1, 1] -> [1, 0, 0, 1];
 [C, 1, 1, 0, 1] -> [0, 0, 3, 1];
 [0, 0, 1, 1, 0] -> [0, 0, [1, 1], Z];
 [C, 0, 1, 1, 0] -> [0, 0, 1, 0, Z];
test_vectors ([a, b] -> y2)
 [0, 0] -> 0;
 2 -> 1;
test_vectors ([!a, b, clk] -> !y1)
 [1, 0, C] -> 1;
end vec
"""

VECTORS_SI = """
ORDER: clk, a, b, c, oe, y1, y2, q1, q2, y3;

VECTORS:
00000LLNNZ
C1011HHHHH
C1101LHLLH
00110LHLLZ
C0110LHLHZ
00010NLNNN
01010NHNNN
C0010LNNNN
"""


def check_order(cupl, library, root):
    """The order of the terms in the CUPL source does not depend on the C
    compiler: C leaves the order in which function arguments are evaluated
    open, and the terms appear in the order they were made. Returns the
    failures."""
    work = root / 'order'
    work.mkdir()
    (work / 'counter.abl').write_text("""module counter
device 'P16V8C';
clk, rst, a pin 1, 2, 3;
q1, q0 pin 15, 14 istype 'reg';
cnt = [q1, q0];
q2 pin 16 istype 'com';
equations
cnt.clk = clk;
when rst then cnt := 0; else cnt := cnt + 1;
q2 = !(q1 & !rst) # (q0 $ a);
end counter
""")
    rc, out = run([cupl, '-j', '-u', library, 'counter.abl'], work)
    synth = work / 'counter.synth'
    text = synth.read_text() if synth.exists() else ''
    want = ['q1.d = rst # !(q1 $ q0);', 'q0.d = rst # !q0;',
            'q2 = !(!rst & !q1) # !(q0 $ a);']
    missing = [line for line in want if line not in text.splitlines()]
    if rc != 0 or missing:
        print(f'order: expected {missing}\n{out[-2000:]}\n{text}')
        return 1
    print('order: as written')
    return 0


def check_fuses(cupl, library, root):
    """A fuses section sets fuses of the JEDEC map; returns the failures."""
    work = root / 'fuses'
    work.mkdir()
    (work / 'f.abl').write_text("""module f
device 'P16V8C';
a, b pin 2, 3;
y pin 19 istype 'com';
fuses
  [2056..2071] = 'V1';
  [2072, 2073] = [1, 1];
equations
y = a & b;
end
""")
    rc, out = run([cupl, '-j', '-u', library, 'f.abl'], work)
    jed = work / 'f.jed'
    fuses = {}
    for field in (jed.read_text() if jed.exists() else '').split('*'):
        field = field.strip()
        if field.startswith('L'):
            start, bits = field[1:].split(None, 1)
            for i, bit in enumerate(bits.replace('\n', '').replace(' ', '')):
                fuses[int(start) + i] = bit
    want = format(0x5631, '016b') + '11'
    got = ''.join(fuses.get(2056 + i, '?') for i in range(18))
    if rc != 0 or got != want:
        print(f'fuses: fuses 2056..2073 are {got}, not {want}\n{out[-2000:]}')
        return 1
    print('fuses: set')
    return 0


def check_devices(cupl, library, root):
    """Device statements with part numbers; returns the failures."""
    failures = 0
    for index, (part, device, pins) in enumerate([
            ('XC9536-10-PC44', 'xc9536pc44', ' 2, 3, 19'), ('LC4032V-75T44I', 'lc4032v-tq44',
            ' 2, 3, 19'), ('P16R4', 'p16r4', ' 2, 3, 19'), ('P750', 'v750', ' 2, 3, 19'),
            ('P2500', 'v2500', ' 2, 3, 4'), ('E0320', 'ep320', ' 2, 3, 19'),
            ('F82S153', 'f153', ' 2, 3, 19'), ('MACH215A', 'mach215', ''),
            ('P20RS8', 'p20rs8', ' 2, 3, 23'), ('E1800', 'ep1800', ' 14, 15, 2')]):
        work = root / f'device{index}'
        work.mkdir()
        (work / 'd.abl').write_text(f"module d\ndevice '{part}';\na, b, y pin{pins};\n"
                                    f"equations\ny = a & b;\nend\n")
        rc, out = run([cupl, '-j', '-u', library, 'd.abl'], work)
        synth = work / 'd.synth'
        if rc != 0 or f'Device   {device};' not in (synth.read_text() if synth.exists() else ''):
            print(f'device {part}: not compiled for {device}\n{out[-2000:]}')
            failures += 1
    # the speed grade of a part number reaches the fitter, as the PROPERTY
    # statement of a CUPL design does, instead of the fastest grade
    for index, (part, prop, pla, fit) in enumerate([
            ('LC4032V-75T44I', 'Property lattice { tPD = 7.5 };', '#$ PROPERTY lattice tPD = 7.5',
             'speed grade -75 (7.5 ns)'),
            ('LC4032V-10TN44C', 'Property lattice { tPD = 10 };', '#$ PROPERTY lattice tPD = 10',
             'speed grade -10 (10 ns)'),
            ('LC4064V-5T44I', 'Property lattice { tPD = 5 };', '#$ PROPERTY lattice tPD = 5',
             'speed grade -5 (5 ns)'),
            ('XC9536-10-PC44', 'Property xilinx { tPD = 10 };', '#$ PROPERTY xilinx tPD = 10', None),
            ('XC9572XL-7-PC44', 'Property xilinx { tPD = 7 };', '#$ PROPERTY xilinx tPD = 7', None)]):
        work = root / f'grade{index}'
        work.mkdir()
        (work / 'd.abl').write_text(f"module d\ndevice '{part}';\na, b, y pin 2, 3, 19;\n"
                                    f"equations\ny = a & b;\nend\n")
        rc, out = run([cupl, '-j', '-u', library, 'd.abl'], work)
        texts = {name: (work / name).read_text() if (work / name).exists() else ''
                 for name in ('d.synth', 'd.pla', 'd.fit')}
        if (rc != 0 or prop not in texts['d.synth'] or pla not in texts['d.pla'] or
                (fit and fit not in texts['d.fit'])):
            print(f'device {part}: the speed grade does not reach the fitter\n'
                  f'{texts["d.synth"][:600]}\n{out[-2000:]}')
            failures += 1
    return failures


FAMILY_CASES = [
    # P32R16: pin 36 clocks the registers of pins 1..4 and 37..40, pin 16
    # those of pins 17..24
    ('p32r16', """module r16
device 'P32R16';
ca, cb, a, b pin 36, 16, 6, 7;
qa, qb pin 1, 17 istype 'reg';
equations
qa := a; qa.clk = ca;
qb := b; qb.clk = cb;
test_vectors ([ca, cb, a, b] -> [qa, qb])
 [.C., 0, 1, 0] -> [1, .X.];
 [0, .C., 0, 0] -> [1, 0];
 [.C., .C., 0, 1] -> [0, 1];
end
""", '-j', None),
    ('p32r16 clock', """module r16
device 'P32R16';
ca, b pin 36, 7;
qb pin 17 istype 'reg';
equations
qb := b; qb.clk = ca;
end
""", '-j', 'qb.clk: the register of pin 17 is clocked by pin 16'),
    # the enable pin of a PROM enables the outputs when it is low
    ('prom', """module rom
device 'RA5P8';
a4, a3, a2, a1, a0 pin 10, 11, 12, 13, 14;
y2, y1, y0 pin 3, 2, 1;
en pin 15;
A = [a4, a3, a2, a1, a0];
truth_table (A -> [y2, y1, y0])
 0 -> [0, 0, 1];
 1 -> [0, 1, 0];
 7 -> [1, 1, 1];
 31 -> [1, 0, 1];
test_vectors ([en, A] -> [y2, y1, y0])
 [0, 0] -> [0, 0, 1];
 [0, 1] -> [0, 1, 0];
 [0, 7] -> [1, 1, 1];
 [0, 31] -> [1, 0, 1];
 [0, 2] -> [0, 0, 0];
 [1, 7] -> [.Z., .Z., .Z.];
end
""", '-h', None),
    # an input declared registered is read through its input register
    ('p19r8r', """module inr
device 'P19R8R';
clk, inclk, d pin 1, 14, 3;
q pin 15 istype 'reg';
d istype 'reg';
equations
q := d; q.clk = clk;
test_vectors ([inclk, clk, d] -> q)
 [.C., 0, 1] -> .X.;
 [0, .C., 0] -> 1;
 [.C., 0, 0] -> 1;
 [0, .C., 1] -> 0;
end
""", '-j', None),
    ('p19r8r enable', """module inr
device 'P19R8R';
clk, d pin 1, 13;
q pin 15 istype 'reg';
d istype 'reg';
equations
q := d; q.clk = clk;
end
""", '-j', 'd: pin 13 of this device has no input register'),
    # each quadrant of the EP1800 has its own clock pin, which leaves the
    # second control term free for the output enable; another quadrant's
    # clock pin clocks through a product term
    ('ep1800', """module q4
device 'E1800';
d, en, c0, c1, c2, c3 pin 50, 48, 17, 19, 51, 53;
q0, q1, q2, q3, p0 pin 2, 23, 36, 57, 3 istype 'reg';
equations
[q0, q1, q2, q3] := d;
q0.clk = c0; q1.clk = c1; q2.clk = c2; q3.clk = c3;
q3.oe = en;
p0 := d; p0.clk = c1;
test_vectors ([d, en, c0, c1, c2, c3] -> [q0, q1, q2, q3, p0])
 [0, 1, .C., .C., .C., .C.] -> [0, 0, 0, 0, 0];
 [1, 1, .C., 0, 0, 0] -> [1, 0, 0, 0, 0];
 [1, 1, 0, .C., 0, 0] -> [1, 1, 0, 0, 1];
 [1, 1, 0, 0, .C., 0] -> [1, 1, 1, 0, 1];
 [1, 1, 0, 0, 0, .C.] -> [1, 1, 1, 1, 1];
 [1, 0, 0, 0, 0, 0] -> [1, 1, 1, .Z., 1];
end
""", '-j', None),
    # pins and buried registers without numbers on the ATV750 and ATV2500
    # are placed in the order of their declaration
    ('p750 unnumbered', """module u
device 'P750';
clk, a, b pin;
q, y pin istype 'reg';
r node istype 'reg';
equations
r := a; r.clk = clk;
q := r; q.clk = clk;
y := b & q; y.clk = clk;
test_vectors ([clk, a, b] -> [q, y])
 [.C., 1, 1] -> [.X., .X.];
 [.C., 0, 1] -> [1, .X.];
 [.C., 0, 1] -> [0, 1];
 [.C., 0, 1] -> [0, 0];
end
""", '-j', None),
    # ... until the device has no pin left that could take one; the
    # message does not blame the clock input of a macrocell
    ('p750 full', """module u
device 'P750';
clk, a pin;
q0..q10 pin istype 'reg';
equations
[q0..q10] := a; [q0..q10].clk = clk;
end
""", '-j', 'q10: no pin of this device is left that can take it'),
    # a pin without a number on another device that is not fitted
    ('p16r4 unnumbered', """module u
device 'P16R4';
a pin 2;
q pin istype 'reg';
equations
q := a;
end
""", '-j', 'q needs a pin number on this device'),
    # input latches: P19L8L is the CUPL p19l8t; the latch holds while its
    # enable pin is high
    ('p19l8l', """module lat
device 'P19L8L';
le, oe, d pin 14, 13, 2;
y pin 15;
d istype 'latch';
equations
y = d; y.oe = !oe;
test_vectors ([le, oe, d] -> y)
 [0, 0, 1] -> 1;
 [0, 0, 0] -> 0;
 [1, 0, 1] -> 0;
 [0, 0, 1] -> 1;
 [0, 1, 1] -> .Z.;
end
""", '-j', None),
    # an input register written as a node: the D input names the pin
    ('p19l8r node', """module nreg
device 'P19L8R';
ck, oe, d pin 14, 13, 2;
y pin 15;
q node 29 istype 'reg_d';
equations
q.d = d; q.clk = ck;
y = q.q; y.oe = !oe;
test_vectors ([ck, oe, d] -> [q, y])
 [.C., 0, 1] -> [1, 1];
 [0, 0, 0] -> [1, 1];
 [.C., 0, 0] -> [0, 0];
end
""", '-j', None),
    ('p19r8r node clock', """module nreg
device 'P19R8R';
clk, d pin 1, 2;
y pin 15;
q node 29 istype 'reg_d';
equations
q.d = d; q.clk = clk;
y := q.q; y.clk = clk;
end
""", '-j', 'q: the input register of pin 2 is clocked by pin 14'),
    ('p19l8r node and pin', """module nreg
device 'P19L8R';
ck, d pin 14, 2;
y, z pin 15, 16;
q node 29 istype 'reg_d';
equations
q.d = d; q.clk = ck;
y = q; z = d;
end
""", '-j', 'd: pin 2 is read through its input register q'),
    # GAL6001 (F6001): input latches as nodes (the input macrocells of
    # pins 2..11 are latched all or none; transparent while ICLK is high),
    # the output clock pin 13 and a product-term clock, a buried register
    ('f6001', """module g6
device 'F6001';
iclk, a, b, ptc, oclk pin 1, 2, 3, 4, 13;
y, q, p, s pin 22, 21, 20, 19;
la node 70 istype 'reg_d';
lb node 71 istype 'reg_d';
r node 28 istype 'reg_d';
q, p, s istype 'reg_d,buffer';
equations
la.d = a; la.lh = iclk;
lb.d = b; lb.lh = iclk;
y = la.q & lb.q;
q := la.q; q.clk = oclk;
p := lb.q; p.clk = ptc;
r := la.q; r.clk = oclk;
s := r; s.clk = oclk;
test_vectors ([iclk, a, b, ptc, oclk] -> [y, q, p, s])
 [1, 1, 1, 0, 0] -> [1, .X., .X., .X.];
 [0, 0, 1, 0, 0] -> [1, .X., .X., .X.];
 [1, 0, 1, 0, 0] -> [0, .X., .X., .X.];
 [1, 1, 0, 0, 0] -> [0, .X., .X., .X.];
 [1, 1, 0, .C., .C.] -> [0, 1, 0, .X.];
 [1, 0, 1, 0, 0] -> [0, 1, 0, .X.];
 [1, 0, 1, 0, .C.] -> [0, 0, 0, 1];
 [1, 0, 1, 0, .C.] -> [0, 0, 0, 0];
 [1, 0, 1, .C., 0] -> [0, 0, 1, 0];
end
""", '-j', None),
    # EP600: pin 1 clocks the registers of pins 3..10 and pin 13 those of
    # 15..22 directly; neither clock pin feeds the array
    ('ep600', """module e6
device 'E0600';
c1, c2, a pin 1, 13, 2;
q1, q2 pin 3, 15 istype 'reg';
equations
q1 := a; q1.clk = c1;
q2 := !a; q2.clk = c2;
test_vectors ([c1, c2, a] -> [q1, q2])
 [.C., .C., 1] -> [1, 0];
 [.C., 0, 0] -> [0, 0];
 [0, .C., 0] -> [0, 1];
end
""", '-j', None),
    # 'invert' on a register of a fitted device puts an inverter between
    # Q and the pin
    ('mach invert', """module mi
device 'MACH215A';
a, ck, s pin;
f pin istype 'reg_d,invert';
g, h pin;
equations
f.d = a; f.clk = ck; f.ap = s;
g = f.q; h = f.pin;
test_vectors ([a, ck, s] -> [f, g, h])
 [0, 0, 1] -> [0, 1, 0];
 [0, .C., 0] -> [1, 0, 1];
 [1, .C., 0] -> [0, 1, 0];
end
""", '-j', None),
    # ABEL 3 gives the attributes of a pin after '='
    ('abel3 attributes', """module a3
device 'P16L8';
a, b pin 2, 3;
!y pin 19 = 'com';
equations
y = a & b;
test_vectors ([a, b] -> y)
 [1, 1] -> 1;
 [0, 1] -> 0;
end
""", '-j', None),
]


def check_families(cupl, library, root):
    """Devices beyond the combinational and registered PALs; returns the failures."""
    failures = 0
    for index, (name, abel, flag, error) in enumerate(FAMILY_CASES):
        work = root / f'family{index}'
        work.mkdir()
        (work / 'f.abl').write_text(abel)
        rc, out = run([cupl, flag, '-s', '-u', library, 'f.abl'], work)
        so = work / 'f.so'
        out += so.read_text() if so.exists() else ''
        if error:
            if rc == 0 or error not in out or 'clock input' in out:
                print(f'{name}: expected "{error}"\n{out[-2000:]}')
                failures += 1
            continue
        made = work / ('f.hex' if flag == '-h' else 'f.jed')
        if rc != 0 or 'user expected' in out or not made.exists():
            synth = work / 'f.synth'
            print(f'{name}: compile or vectors failed\n{out[-3000:]}\n'
                  + (synth.read_text() if synth.exists() else ''))
            failures += 1
        else:
            print(f'{name}: vectors pass')
    return failures


def vector_case(cupl, library, work, name, device, abel, error):
    """Simulate a module: error None if the vectors must pass, else the
    message of the failure; returns the failures."""
    (work / (name + '.abl')).write_text(abel)
    rc, out = run([cupl, '-j', '-s', '-u', library, device, name + '.abl'], work)
    so = work / (name + '.so')
    out += so.read_text() if so.exists() else ''
    if error is None and (rc != 0 or 'user expected' in out):
        print(f'vectors {name}: the vectors fail\n{out[-3000:]}')
        return 1
    if error is not None and (rc == 0 or error not in out):
        print(f'vectors {name}: expected "{error}"\n{out[-3000:]}')
        return 1
    return 0


def check_vectors(cupl, library, root):
    """Simulate the test vectors of a module; returns the failures."""
    failures = 0
    work = root / 'vectors'
    work.mkdir()
    source = work / 'vec.abl'
    source.write_text(VECTORS_ABEL.lstrip())
    rc, out = run([cupl, '-j', '-s', '-u', library, 'g22v10', source], work)
    si = work / 'vec.si'
    text = si.read_text() if si.is_file() else ''
    if rc != 0 or VECTORS_SI not in text or '*V0008 ' not in (work / 'vec.jed').read_text():
        print(f'vectors: simulation failed or wrong vectors\n{out[-3000:]}\n{text}')
        failures += 1
    else:
        print('vectors: simulated')
    # a wrong expectation fails the simulation
    source.write_text(VECTORS_ABEL.lstrip().replace('[1, 0, C] -> 1;', '[1, 0, C] -> 0;'))
    rc, out = run([cupl, '-j', '-s', '-u', library, 'g22v10', source], work)
    if rc == 0 or 'user expected (H) for y1' not in out + (work / 'vec.so').read_text():
        print(f'vectors: a wrong expectation was not reported\n{out[-3000:]}')
        failures += 1
    # a .X. in the header is a column that is not used; an input no
    # vector names is held at 0
    (work / 'vec2.abl').write_text("""module vec2
a, b, c pin 2, 3, 4;
y pin 19 istype 'com';
X = .X.;
A = [a, X, b];
equations
y = a & b & !c;
test_vectors (A -> [y])
 [1, 0, 1] -> 1;
 [0, 1, 1] -> 0;
end
""")
    rc, out = run([cupl, '-j', '-s', '-u', library, 'g16v8', 'vec2.abl'], work)
    si2 = work / 'vec2.si'
    if rc != 0 or 'ORDER: a, b, y, c;' not in (si2.read_text() if si2.exists() else ''):
        print(f'vectors: a .X. column was not left out\n{out[-3000:]}')
        failures += 1
    # .P. preloads registers of any polarity
    (work / 'vec3.abl').write_text("""module vec3
clk, a pin 1, 2;
q1 pin 23 istype 'reg,invert';
q0 pin 22 istype 'reg,buffer';
!q2 pin 21 istype 'reg';
Q = [q2, q1, q0];
equations
Q.clk = clk;
Q := Q;
test_vectors ([clk, a, Q] -> Q)
 [.P., 0, 5] -> .X.;
 [0, 0, .X.] -> 5;
 [.C., 0, .X.] -> 5;
 [.P., 0, 2] -> .X.;
 [.C., 0, .X.] -> 2;
end
""")
    rc, out = run([cupl, '-j', '-s', '-u', library, 'g22v10', 'vec3.abl'], work)
    if rc != 0:
        print(f'vectors: preload failed\n{out[-3000:]}\n' + (work / 'vec3.so').read_text()[-2000:])
        failures += 1
    # bidirectional pins: a vector drives them where the header lists them
    # as inputs, or checks them as outputs; an output enabled in the same
    # row keeps the value the pin drives
    failures += vector_case(cupl, library, work, 'bidir', 'g22v10', """module bidir
dir pin 2;
a1, a0 pin 23, 22 istype 'com';
b1, b0 pin 21, 20 istype 'com';
A = [a1, a0]; B = [b1, b0];
equations
A.oe = dir; B.oe = !dir;
A = B.pin; B = A.pin;
test_vectors ([A, B, dir] -> [A, B])
 [.X., .X., 0] -> [.Z., .X.];
 [.X., .X., 1] -> [.X., .Z.];
 [2, .X., 0] -> [.X., 2];
 [.X., 1, 1] -> [1, .X.];
test_vectors ([dir, A] -> [A])
 [0, 3] -> .X.;
 [1, .X.] -> .X.;
end
""", None)
    failures += vector_case(cupl, library, work, 'bidir', 'g22v10', """module bidir
dir pin 2;
a1, a0 pin 23, 22 istype 'com';
b1, b0 pin 21, 20 istype 'com';
A = [a1, a0]; B = [b1, b0];
equations
A.oe = dir; B.oe = !dir;
A = B.pin; B = A.pin;
test_vectors ([A, B, dir] -> [A, B])
 [2, .X., 0] -> [.X., 1];
end
""", 'user expected (H) for b0')
    # registered outputs read back at their pins while disabled
    failures += vector_case(cupl, library, work, 'bidirq', 'p32vx10', """module bidirq
clk, ena pin 1, 4;
!q1, q0 pin 14, 15 istype 'reg';
f1, f0 pin 16, 17 istype 'com';
Q = [q1, q0]; F = [f1, f0];
equations
Q.clk = clk; Q.oe = !ena;
Q := Q + 1;
F = Q.pin;
test_vectors ([clk, ena, Q] -> [Q, F])
 [0, 1, 2] -> [.Z., 2];
 [0, 1, 1] -> [.Z., 1];
end
""", None)
    # a clock pulse after a vector that left the clock at 1 still clocks,
    # and a signal may have the name of a simulator keyword
    failures += vector_case(cupl, library, work, 'clk1', 'g22v10', """module clk1
clk, Set pin 1, 2;
q pin 23 istype 'reg,buffer';
equations
q := Set; q.clk = clk;
test_vectors ([clk, Set] -> q)
 [1, 1] -> .X.;
 [.C., 1] -> 1;
 [.C., 0] -> 0;
 [1, 0] -> 0;
 [.C., 1] -> 1;
end
""", None)
    # without test vectors the generated file goes away
    source.write_text(VECTORS_ABEL.lstrip().split('test_vectors')[0] + 'end vec\n')
    rc, out = run([cupl, '-j', '-u', library, 'g22v10', source], work)
    if rc != 0 or si.exists():
        print(f'vectors: the generated .si was not removed\n{out[-3000:]}')
        failures += 1
    # a .si written by hand stays
    si.write_text('/* by hand */\n')
    source.write_text(VECTORS_ABEL.lstrip())
    rc, out = run([cupl, '-j', '-u', library, 'g22v10', source], work)
    if rc != 0 or si.read_text() != '/* by hand */\n' or 'not generated from ABEL-HDL' not in out:
        print(f'vectors: a .si written by hand was changed\n{out[-3000:]}')
        failures += 1
    return failures


def check_carry(cupl, library, root):
    """@carry makes carry nodes that a fitter places; returns the failures."""
    failures = 0
    work = root / 'carrynodes'
    work.mkdir()
    pal = (CARRY_ABEL.replace('pin 18', 'pin 19').replace('pin 5, 1;', 'pin 1, 2;')
           .replace('pin 2, 3, 4;', 'pin 3, 4, 5;').replace('pin 11, 12, 13, 14', 'pin 18, 17, 16, 20')
           .replace('B = [0, b2..b0];', 'B = [0, 0, b1, b0];'))
    for name, device, text, want in [
            ('fitted', 'xc9536pc44', CARRY_ABEL, ['PINNODE = _carry1;', 'PINNODE = _carry2;']),
            ('none', 'xc9536pc44', CARRY_ABEL.replace('@carry 2;', '@carry 0;'), []),
            ('pal', 'g22v10', pal, [])]:
        (work / f'{name}.abl').write_text(text.lstrip())
        rc, out = run([cupl, '-j', '-u', library, device, f'{name}.abl'], work)
        synth = work / f'{name}.synth'
        nodes = [l.strip() for l in (synth.read_text() if synth.exists() else '').splitlines()
                 if l.startswith('PINNODE = _carry')]
        if rc != 0 or nodes != want:
            print(f'carry {name}: carry nodes {nodes}, not {want}\n{out[-2000:]}')
            failures += 1
        else:
            print(f'carry {name}: {len(nodes)} carry nodes')
    return failures


def check_keep(cupl, library, root):
    """A node without a number declared 'keep' stays a node where a fitter
    places nodes, as cupl -za writes the PINNODEs of a CUPL design; without
    'keep', or on a device without a fitter, it is collapsed into its users.
    Returns the failures."""
    failures = 0
    work = root / 'keep'
    work.mkdir()
    text = """module k
a, b, c, d pin;
n node istype 'com,keep';
m node istype 'com';
y pin istype 'com';
equations
n = a $ b $ c;
m = n & d;
y = m # !n & !d;
end
"""
    pal = text.replace('a, b, c, d pin;', 'a, b, c, d pin 1, 2, 3, 4;').replace('y pin', 'y pin 19')
    for name, device, abel, want in [
            ('fitted', 'f1504plcc84', text, ['PINNODE = n;']),
            ('mach', 'mach111', text, ['PINNODE = n;']),
            ('pal', 'g16v8', pal, [])]:
        (work / f'{name}.abl').write_text(abel)
        rc, out = run([cupl, '-j', '-u', library, device, f'{name}.abl'], work)
        synth = work / f'{name}.synth'
        nodes = [l.strip() for l in (synth.read_text() if synth.exists() else '').splitlines()
                 if l.startswith('PINNODE')]
        if rc != 0 or nodes != want:
            print(f'keep {name}: nodes {nodes}, not {want}\n{out[-2000:]}')
            failures += 1
        else:
            print(f'keep {name}: {len(nodes)} kept nodes')
    return failures


def check_pin_read(cupl, library, root):
    """x.PIN of a combinational output reads the pin, which follows what
    drives it from outside while the output is disabled, not the sum;
    returns the failures."""
    work = root / 'pinread'
    work.mkdir()
    (work / 'p.abl').write_text("""module p
clk, a, en, c pin 5, 1, 2, 3;
y pin 14 istype 'com';
z pin 18 istype 'com';
q pin 11 istype 'reg';
equations
y = a; y.oe = en;
z = y.PIN $ c;
q := y.PIN; q.clk = clk;
end
""")
    rc, out = run([cupl, '-j', '-u', library, 'xc9536pc44', 'p.abl'], work)
    synth = work / 'p.synth'
    lines = {l.strip() for l in (synth.read_text() if synth.exists() else '').splitlines()}
    want = {'z = y.io $ c;', 'q.d = y.io;'}
    if rc != 0 or not want <= lines:
        print(f'pin read: {sorted(want - lines)} missing\n{out[-2000:]}')
        return 1
    print('pin read: y.PIN reads y.io')
    return 0


def check_mach_clock(cupl, library, root):
    """The clock of a MACH register reaches machfitr as its clock term
    (.ck, the PLA's .C), from a clock pin with a number or without one, as
    in a CUPL design; returns the failures."""
    failures = 0
    work = root / 'machclock'
    work.mkdir()
    text = """module mc
device 'MACH111';
clk{pin} pin{number};
a, b pin;
q0, q1 pin istype 'reg';
equations
[q0, q1].clk = clk{pin};
q0 := a & b;
q1 := q0 # a;
end
"""
    for name, pin, number in [('unnumbered', '', ''), ('numbered', '', ' 13'),
                              ('second', '2', ' 35')]:
        (work / f'{name}.abl').write_text(text.format(pin=pin, number=number))
        rc, out = run([cupl, '-j', '-u', library, f'{name}.abl'], work)
        synth = work / f'{name}.synth'
        lines = {l.strip() for l in (synth.read_text() if synth.exists() else '').splitlines()}
        pla = work / f'{name}.pla'
        outputs = next((l.split()[1:] for l in (pla.read_text() if pla.exists() else '').splitlines()
                        if l.startswith('.ob')), [])
        want = {f'q0.ck = clk{pin};', f'q1.ck = clk{pin};'}
        if rc != 0 or not want <= lines or not {'q0.C', 'q1.C'} <= set(outputs):
            print(f'mach clock {name}: {sorted(want - lines)} missing or no .C in {outputs}\n'
                  f'{out[-2000:]}')
            failures += 1
        else:
            print(f'mach clock {name}: clk{pin} is the clock term of the registers')
    return failures


def check_unnumbered_pin_read(cupl, library, root):
    """x.PIN of a combinational output without a pin number reads the pin
    (.io) where a fitter places it, as for a numbered one; returns the
    failures."""
    failures = 0
    work = root / 'pinread_unnumbered'
    work.mkdir()
    text = """module pu
a, en, c pin;
y, z pin istype 'com';
equations
y = a; y.oe = en;
z = y.PIN & c;
end
"""
    for device in ('mach111', 'xc9536pc44', 'f1502plcc44'):
        name = device.replace('pc44', '').replace('plcc44', '')
        (work / f'{name}.abl').write_text(text)
        rc, out = run([cupl, '-j', '-u', library, device, f'{name}.abl'], work)
        synth = work / f'{name}.synth'
        lines = {l.strip() for l in (synth.read_text() if synth.exists() else '').splitlines()}
        want = {'z = y.io & c;'}
        if rc != 0 or not want <= lines:
            print(f'pin read {device}: {sorted(want - lines)} missing\n{out[-2000:]}')
            failures += 1
        else:
            print(f'pin read {device}: y.PIN of a pin without a number reads y.io')
    return failures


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
    with tempfile.TemporaryDirectory(prefix='fusecraft abel ') as directory:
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
            preload = []
            if name in PRELOAD:
                preload = ['--preload-left', PRELOAD[name], '--preload-right', PRELOAD[name]]
            rc, out = run([jedcompare, '-u', library, '-d', device, '--sequential'] + preload
                          + [work / (name + '.jed'), ref / 'expect.jed'], work)
            if rc != 0:
                print(f'{name}: not equivalent\n{out[-4000:]}\n'
                      + (work / (name + '.synth')).read_text())
                failures += 1
            else:
                print(f'{name}: {out.strip().splitlines()[-1]}')
        failures += check_vectors(cupl, library, root)
        failures += check_devices(cupl, library, root)
        failures += check_families(cupl, library, root)
        failures += check_fuses(cupl, library, root)
        failures += check_order(cupl, library, root)
        failures += check_carry(cupl, library, root)
        failures += check_keep(cupl, library, root)
        failures += check_pin_read(cupl, library, root)
        for index, (abel, device, expected) in enumerate(ERRORS):
            work = root / f'error{index}'
            work.mkdir()
            (work / 'e.abl').write_text(abel)
            command = [cupl, '-j', '-u', library] + ([device] if device else []) + ['e.abl']
            rc, out = run(command, work)
            if rc == 0 or expected not in out or (work / 'e.jed').exists():
                print(f'error case {index}: expected "{expected}"\n{out[-2000:]}')
                failures += 1
        failures += check_mach_clock(cupl, library, root)
        failures += check_unnumbered_pin_read(cupl, library, root)
    if failures:
        print(f'{failures} failure(s)')
        return 1
    print('all ABEL-HDL cases passed')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
