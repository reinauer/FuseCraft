#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""cupl -j fits ispMACH 4000 designs with machfitr, and they behave as designed.

Reference maps: designs for lc4032v-tq48 whose fuse maps are also written
by hand as configurations (jededit --config, macrocell by macrocell).
jedcompare --sequential proves the fitted map equivalent to the
hand-written one from power-up: combinational logic with an XOR and a
complemented sum, an output with a term output enable and its pin read
back (also while it is disabled); a D and a T flip-flop with reset, a
latch, a clock enable and a register on the falling clock edge; a
combinational and a registered buried node (NODE, PINNODE); a D and a T
flip-flop and a latch on pins declared active low, with reset or
preset, one of them a tristate register whose pin is read back, and a
register reading two of them; a register and a latch with only a
preset, which power up low; three groups of outputs sharing an enable:
an input, the complement of an input and a product term. jedsim checks
the power-up levels of the active-low pins (high) and of the preset
registers (low). csim checks one set of vectors on D registers with
reset and preset on pins declared active low, a tristate one read back
and a buried node, against the equations of the design (signal values)
and against the fitted map (pin levels). The groups that share an
enable must each use one global output enable: the inputs their GOE
pins, the term a line of the OE bus that one GLB drives (the
hand-written map gives every output its own term 4).

A counter design on lc4032b-tq44, la4064zc-tq48, lc4064ze-tq100 (its
enable on the dedicated input pin 12), lc4256v-tq100 (inputs on the
pins bonded as inputs only) and lc4512v-tq176 with the pins given, and
on lc4128v-tq144, lc4256ze-tq144 and lc4384v-tq176 with no pin given but
the clock (the fitter places them, NOTE PINS names them): a 4-bit T
flip-flop counter with enable and asynchronous reset, its terminal count
on a tristate output, a register with an asynchronous preset, a toggle
register with clock enable, a bidirectional pin and logic that reads it
back. jedsim steps every fuse map through 120 random clock cycles and
every output level is compared with a model of the design written here.
The pins the design gives are the pins of the map. The counter written
with D flip-flops instead is proved equivalent from power-up (jedcompare
--sequential) on lc4064ze-tq100 and lc4512v-tq176.

machfitr refuses an output on a pin whose I/O cell drives no pad
(lc4128v-tq100 pin 23) and cupl reports the failed fit.

Usage: machfitr_lc4k.py <bindir>
"""
import os
from pathlib import Path
import random
import re
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
suffix = '.exe' if os.name == 'nt' else ''
if not (bindir / ('machfitr' + suffix)).is_file():
    print('machfitr was not built')
    sys.exit(77)
library = bindir.parent / 'share/lincupl/lincupl.dl'
env = dict(os.environ, LIBCUPL=str(library))
for key in ('LINCUPL_SHARE', 'LINCUPL_FITTERS', 'FITTERDIR', 'LINCUPL_PLA_XOR'):
    env.pop(key, None)

HEADER = ('Name {name}; PartNo 1; Date 1/1/26; Revision 1; Designer x; Company x;\n'
          'Assembly x; Location x; Device {device};\n')


def run(tool, args, cwd, ok=True):
    p = subprocess.run([str(bindir / (tool + suffix)), *args], cwd=cwd, env=env,
                       capture_output=True, text=True, timeout=300)
    if ok:
        assert p.returncode == 0, (tool, args, p.stdout + p.stderr)
    return p


def fit(work, name, device, body):
    (work / (name + '.pld')).write_text(HEADER.format(name=name, device=device) + body)
    jed = work / (name + '.jed')
    if jed.exists():
        jed.unlink()
    p = run('cupl', ['-j', name + '.pld'], work, ok=False)
    return p, p.stdout + p.stderr, jed


def fitted(work, name, device, body):
    p, output, jed = fit(work, name, device, body)
    assert p.returncode == 0 and 'machfitr' in output, (name, device, output)
    assert jed.is_file(), (name, device)
    return jed


def note_pins(jed):
    """name: pin number, from the NOTE PINS fields of the map"""
    return {m.group(1): int(m.group(2)) for m in
            re.finditer(r'^NOTE PINS (\S+) : (\d+) :', jed.read_text(), re.M)}


# ---- reference maps ----------------------------------------------------
# LC4032V-T48: the I/O cells A0-A5 are pins 44-48 and 2, A6-A10 pins 3, 4,
# 7, 8 and 9, A13 pin 15, B6 pin 27, B15 pin 41; CLK0 is pin 43.
COMB_CFG = '''device LC4032V-T48
fill pt 0
mc A0 func=comb cluster=self invert=off
io A0 orp=0 mode=bypass oe=on
pt A0 0 A1.pin A2.pin
pt A0 1 !A3.pin
mc A4 func=comb xor=pt0 cluster=self invert=off
io A4 orp=0 mode=bypass oe=on
pt A4 0 A1.pin
pt A4 1 A2.pin
mc A5 func=comb cluster=self invert=on
io A5 orp=0 mode=bypass oe=on
pt A5 0 A1.pin A2.pin
pt A5 1 A3.pin
mc B15 func=comb cluster=self invert=off pt4oe=on
pt B15 0 A1.pin A3.pin
pt B15 4 A2.pin
io B15 orp=0 oe=pt4 mode=bypass
mc B6 func=comb cluster=self invert=off
pt B6 0 B15.pin !A1.pin
io B6 orp=0 oe=on mode=bypass
'''
COMB = '''PIN 45 = a; PIN 46 = b; PIN 47 = c;
PIN 44 = x; PIN 48 = y; PIN 2 = z; PIN 41 = t; PIN 27 = r;
x = a & b # !c;
y = a $ b;
z = !(a & b # c);
t = a & c;
t.oe = b;
r = t & !a;
'''
SEQ_CFG = '''device LC4032V-T48
fill pt 0
glb A bclk01=pair0
mc A6 func=d clock=bclk0 cluster=self invert=off init=reset initsrc=pt3
pt A6 0 A1.pin
pt A6 3 A2.pin
mc A7 func=t clock=bclk0 cluster=self invert=off init=reset initsrc=pt3
pt A7 0 A1.pin
pt A7 3 A2.pin
mc A8 func=latch clock=bclk0 cluster=self invert=off
pt A8 0 A1.pin
mc A9 func=d clock=bclk0 ce=pt2 cluster=self invert=off
pt A9 0 A1.pin
pt A9 2 A3.pin
mc A13 func=d clock=bclk1 cluster=self invert=off
pt A13 0 A1.pin
io A6 orp=0 mode=bypass oe=on
io A7 orp=0 mode=bypass oe=on
io A8 orp=0 mode=bypass oe=on
io A9 orp=0 mode=bypass oe=on
io A13 orp=0 mode=bypass oe=on
'''
SEQ = '''PIN 43 = clk; PIN 45 = d; PIN 46 = rst; PIN 47 = ce;
PIN 3 = q; PIN 4 = t; PIN 7 = l; PIN 8 = e; PIN 15 = f;
q.d = d; q.ck = clk; q.ar = rst;
t.t = d; t.ck = clk; t.ar = rst;
l.l = d; l.le = clk;
e.d = d; e.ck = clk; e.ce = ce;
f.d = d; f.ck = !clk;
'''
# Buried nodes: n is placed by the fitter, m has a node number.
NODE_CFG = '''device LC4032V-T48
fill pt 0
glb B bclk01=pair0
mc B0 func=comb cluster=self invert=off
pt B0 0 A1.pin A2.pin
io B0 oe=off
mc B1 func=d clock=bclk0 cluster=self invert=off init=reset initsrc=pt3
pt B1 0 B0 !A3.pin
pt B1 1 !B0 A3.pin
pt B1 3 !A2.pin
io B1 oe=off
mc A0 func=comb cluster=self invert=off
pt A0 0 B0
pt A0 1 B1
io A0 orp=0 mode=bypass oe=on
mc A4 func=comb cluster=self invert=off
pt A4 0 !B0 A3.pin
io A4 orp=0 mode=bypass oe=on
mc A5 func=comb cluster=self invert=on
pt A5 0 B1
io A5 orp=0 mode=bypass oe=on
'''
NODE = '''PIN 43 = clk; PIN 45 = a; PIN 46 = b; PIN 47 = c;
PIN 44 = y; PIN 48 = z; PIN 2 = w;
NODE n;
PINNODE 60 = m;
n = a & b;
m.d = n $ c; m.ck = clk; m.ar = !b;
y = n # m;
z = !n & c;
w = !m;
'''
# Registers and a latch on pins declared active low: the pin shows the
# complement of the signal, a reset sets the signal low and the pin high,
# and every one of them powers up with its pin high. r reads the pin of
# the tristate register e (the pad, also while it is disabled), u the
# registers q and t.
ALOW_CFG = '''device LC4032V-T48
fill pt 0
glb A bclk01=pair0
mc A6 func=d clock=bclk0 cluster=self invert=on init=set initsrc=pt3
pt A6 0 A1.pin
pt A6 3 A2.pin
mc A7 func=t clock=bclk0 cluster=self invert=off init=set initsrc=pt3 async=pt2
pt A7 0 A1.pin
pt A7 2 A3.pin
mc A8 func=latch clock=bclk0 cluster=self invert=on init=set initsrc=pt3
pt A8 0 A1.pin
pt A8 3 A2.pin
mc A9 func=d clock=bclk0 cluster=self invert=on init=set initsrc=pt3 async=pt2 pt4oe=on
pt A9 0 A1.pin
pt A9 2 A3.pin
pt A9 4 A4.pin
mc A10 func=comb cluster=self invert=off
pt A10 0 !A9.pin
mc A12 func=d clock=bclk0 cluster=self invert=off init=reset initsrc=pt3
pt A12 0 !A6 A7
io A6 orp=0 mode=bypass oe=on
io A7 orp=0 mode=bypass oe=on
io A8 orp=0 mode=bypass oe=on
io A9 orp=0 mode=bypass oe=pt4
io A10 orp=0 mode=bypass oe=on
io A12 orp=0 mode=bypass oe=on
'''
ALOW = '''PIN 43 = clk; PIN 45 = d; PIN 46 = rst; PIN 47 = set; PIN 48 = oe;
PIN 3 = !q; PIN 4 = !t; PIN 7 = !l; PIN 8 = !e; PIN 9 = r; PIN 14 = u;
q.d = d; q.ck = clk; q.ar = rst;
t.t = d; t.ck = clk; t.ap = set;
l.l = d; l.le = clk; l.ar = rst;
e.d = d; e.ck = clk; e.ap = set; e.oe = oe;
r = e;
u.d = q & !t; u.ck = clk;
'''
# A register with a preset only powers up low; so does a latch with one.
PRE_CFG = '''device LC4032V-T48
fill pt 0
glb A bclk01=pair0
mc A6 func=d clock=bclk0 cluster=self invert=off init=reset initsrc=pt3 async=pt2
pt A6 0 A1.pin
pt A6 2 A2.pin
mc A7 func=latch clock=bclk0 cluster=self invert=off init=reset initsrc=pt3 async=pt2
pt A7 0 A1.pin
pt A7 2 A2.pin
io A6 orp=0 mode=bypass oe=on
io A7 orp=0 mode=bypass oe=on
'''
PRE = '''PIN 43 = clk; PIN 45 = a; PIN 46 = set;
PIN 3 = p; PIN 4 = h;
p.d = a; p.ck = clk; p.ap = set;
h.l = a; h.le = clk; h.ap = set;
'''
# Outputs that share an enable: the input en (pin 44, a GOE pin), the
# complement of en2 (pin 41, the other one) and the term a & !b. The map
# written by hand gives each output its term 4.
GOE_CFG = '''device LC4032V-T48
fill pt 0
mc A5 func=comb cluster=self invert=off pt4oe=on
pt A5 0 A1.pin
pt A5 4 A0.pin
mc A6 func=comb cluster=self invert=off pt4oe=on
pt A6 0 A2.pin
pt A6 4 A0.pin
mc A7 func=comb cluster=self invert=off pt4oe=on
pt A7 0 A1.pin A2.pin
pt A7 4 A0.pin
mc A8 func=comb cluster=self invert=off pt4oe=on
pt A8 0 A1.pin
pt A8 1 A3.pin
pt A8 4 A0.pin
mc A9 func=comb cluster=self invert=off pt4oe=on
pt A9 0 !A1.pin
pt A9 4 !B15.pin
mc A10 func=comb cluster=self invert=off pt4oe=on
pt A10 0 A2.pin !A3.pin
pt A10 1 !A2.pin A3.pin
pt A10 4 !B15.pin
mc A12 func=comb cluster=self invert=off pt4oe=on
pt A12 0 A3.pin
pt A12 4 A1.pin !A2.pin
mc A13 func=comb cluster=self invert=on pt4oe=on
pt A13 0 A3.pin
pt A13 4 A1.pin !A2.pin
mc A14 func=comb cluster=self invert=off pt4oe=on
pt A14 0 A1.pin A3.pin
pt A14 4 A1.pin !A2.pin
io A5 orp=0 mode=bypass oe=pt4
io A6 orp=0 mode=bypass oe=pt4
io A7 orp=0 mode=bypass oe=pt4
io A8 orp=0 mode=bypass oe=pt4
io A9 orp=0 mode=bypass oe=pt4
io A10 orp=0 mode=bypass oe=pt4
io A12 orp=0 mode=bypass oe=pt4
io A13 orp=0 mode=bypass oe=pt4
io A14 orp=0 mode=bypass oe=pt4
'''
GOE = '''PIN 45 = a; PIN 46 = b; PIN 47 = c; PIN 44 = en; PIN 41 = en2;
PIN 2 = y0; PIN 3 = y1; PIN 4 = y2; PIN 7 = y3; PIN 8 = x0; PIN 9 = x1;
PIN 14 = z0; PIN 15 = z1; PIN 16 = z2;
y0 = a; y1 = b; y2 = a & b; y3 = a # c;
[y0..3].oe = en;
x0 = !a; x1 = b $ c;
[x0..1].oe = !en2;
z0 = c; z1 = !c; z2 = a & c;
[z0..2].oe = a & !b;
'''
GOE_GROUPS = {'en': (2, 3, 4, 7), 'en2': (8, 9), 'term': (14, 15, 16)}

# ---- csim on active-low registers --------------------------------------
# D registers on pins declared active low, with reset, with preset and a
# tristate one whose pin r reads; u reads two of them, w a buried node
# declared active low. The vectors give signal values: csim checks them
# on the equations of the design and, with the active-low columns turned
# into pin levels, on the fitted map.
CSIM = '''PIN 43 = clk; PIN 45 = d; PIN 46 = rst; PIN 47 = pre; PIN 48 = oe;
PIN 3 = !q; PIN 4 = !p; PIN 8 = !e; PIN 9 = r; PIN 14 = u; PIN 15 = !w;
NODE !n;
q.d = d; q.ck = clk; q.ar = rst;
p.d = d; p.ck = clk; p.ap = pre;
e.d = d; e.ck = clk; e.ap = pre; e.oe = oe;
r = e;
u.d = !q & p; u.ck = clk;
n.d = d; n.ck = clk; n.ar = rst;
w = n;
'''
CSIM_COLUMNS = [('clk', 43), ('d', 45), ('rst', 46), ('pre', 47), ('oe', 48),
                ('q', 3), ('p', 4), ('e', 8), ('r', 9), ('u', 14), ('w', 15)]
CSIM_LOW = {'q', 'p', 'e', 'w'}
# clk d rst pre oe, then q p e r u w
CSIM_VECTORS = '''0 0 0 0 1  LLLLLL
C 1 0 0 1  HHHHLH
0 1 1 0 1  LHHHLL
C 0 0 0 1  LLLLHL
0 0 0 1 1  LHHHHL
C 0 0 0 1  LLLLHL
C 1 0 0 0  HHZNLH
C 1 1 0 1  LHHHHL
C 0 0 1 1  LHHHHL
'''

# ---- the counter -------------------------------------------------------
SIGNALS = ['en', 'rst', 'set', 'oe', 'dir', 'a', 'b',
           'q0', 'q1', 'q2', 'q3', 'tc', 'p', 'e', 't', 'r']
COUNT_T = '''q0.t = en;
q1.t = en & q0;
q2.t = en & q0 & q1;
q3.t = en & q0 & q1 & q2;
'''
COUNT_D = '''q0.d = q0 $ en;
q1.d = q1 $ (en & q0);
q2.d = q2 $ (en & q0 & q1);
q3.d = q3 $ (en & q0 & q1 & q2);
'''
COUNTER = '''[q0..3].ck = clk;
[q0..3].ar = rst;
tc = en & q0 & q1 & q2 & q3;
tc.oe = oe;
p.d = a & b;
p.ck = clk;
p.ap = set;
e.d = !e;
e.ck = clk;
e.ce = b;
e.ar = rst;
t = a $ b;
t.oe = dir;
r = t & !a;
'''
# part: (clock pin, the other pins in the order of SIGNALS, or None)
PARTS = {
    'lc4032b-tq44': (39, [2, 3, 4, 7, 8, 9, 13, 14, 15, 16, 18, 19, 20, 21, 22, 24]),
    'la4064zc-tq48': (43, [2, 3, 4, 7, 8, 9, 10, 14, 15, 16, 17, 20, 21, 22, 23, 24]),
    'lc4064ze-tq100': (89, [12, 4, 5, 6, 8, 9, 10, 11, 14, 15, 16, 17, 19, 20, 21, 22]),
    'lc4128v-tq144': (128, None),
    'lc4256v-tq100': (89, [12, 23, 27, 62, 73, 77, 3, 15, 30, 44, 50, 56, 66, 80, 93, 98]),
    'lc4256ze-tq144': (128, None),
    'lc4384v-tq176': (154, None),
    'lc4512v-tq176': (154, [5, 20, 30, 39, 50, 60, 72, 85, 96, 105, 115, 125, 138, 148, 160, 172]),
}


def counter(clock, pins, count):
    text = 'PIN %d = clk;\n' % clock
    for n, name in enumerate(SIGNALS):
        text += 'PIN %s= %s;\n' % ('%d ' % pins[n] if pins else '', name)
    return text + count + COUNTER


def step_counter(bindir, work, jed, pins, seed):
    """jedsim through random cycles; every output against the model"""
    rng = random.Random(seed)
    commands, expect = [], []

    def drive(**levels):
        commands.append('set ' + ' '.join('P%d=%s' % (pins[k], v) for k, v in levels.items()))

    def check(what, **levels):
        expect.append((what, levels))

    q = e = 0
    p = None
    drive(clk=0, en=0, rst=1, set=1, oe=0, dir=1, a=0, b=0)
    commands.append('step')
    q, e, p = 0, 0, 1
    check('reset', q0=0, q1=0, q2=0, q3=0, e=0, p=1, tc='Z', t=0, r=0)
    drive(rst=0, set=0)
    commands.append('step')
    check('released', q0=0, q1=0, q2=0, q3=0, e=0, p=1, tc='Z', t=0, r=0)
    for n in range(120):
        en, oe, d, a, b = (rng.random() < 0.5 for _ in range(5))
        rst = rng.random() < 0.08
        st = rng.random() < 0.08
        drive_t = rng.random() < 0.5
        levels = dict(en=int(en), oe=int(oe), dir=int(d), a=int(a), b=int(b),
                      rst=int(rst), set=int(st))
        levels['t'] = '*' if d else int(drive_t)
        drive(**levels)
        commands.append('clock P%d' % pins['clk'])
        if rst:
            q, e = 0, 0
        else:
            q = (q + en) & 15
            e ^= b
        p = 1 if st else int(a and b)
        t = int(a != b) if d else int(drive_t)
        want = {'q%d' % i: q >> i & 1 for i in range(4)}
        want.update(e=e, p=p, tc=int(en and q == 15) if oe else 'Z', r=int(t and not a))
        if d:
            want['t'] = t
        check('cycle %d en=%d rst=%d set=%d' % (n, en, rst, st), **want)
    proc = subprocess.run([str(bindir / ('jedsim' + suffix)), '--no-names', jed.name],
                          input='\n'.join(commands) + '\n', cwd=work, env=env,
                          capture_output=True, text=True, timeout=300)
    assert proc.returncode == 0, proc.stdout + proc.stderr
    shows = [line for line in proc.stdout.splitlines() if '| out:' in line]
    assert len(shows) == len(expect), (len(shows), len(expect), proc.stdout[-2000:])
    name = {'P%d' % v: k for k, v in pins.items()}
    for line, (what, levels) in zip(shows, expect):
        got = {name.get(k, k): v for k, v in
               (w.split('=') for w in line.split('| out:')[1].split())}
        for signal, value in levels.items():
            level = value if isinstance(value, str) else 'H' if value else 'L'
            assert got.get(signal) == level, '%s: %s: %s is %s, want %s\n%s' % (
                jed, what, signal, got.get(signal), level, line)
    return len(expect)


def simulate(work, jed, commands):
    """jedsim; the output levels of every transition, by pin number"""
    proc = subprocess.run([str(bindir / ('jedsim' + suffix)), '--no-names', jed.name],
                          input='\n'.join(commands) + '\n', cwd=work, env=env,
                          capture_output=True, text=True, timeout=300)
    assert proc.returncode == 0, proc.stdout + proc.stderr
    return [{int(k[1:]): v for k, v in (w.split('=') for w in line.split('| out:')[1].split())}
            for line in proc.stdout.splitlines() if '| out:' in line]


def output_enables(work, jed):
    """pin: the output enable of its I/O cell; OE bus line: the GLBs that drive it"""
    text = run('jedinspect', ['--config', jed.name], work).stdout
    enables = {int(m.group(2)): m.group(1) for m in
               re.finditer(r'^io \S+ .*\boe=(\S+).*# pin (\d+)', text, re.M)}
    bus = {}
    for m in re.finditer(r'^glb (\S+) (.*)$', text, re.M):
        for line in re.findall(r'\boebus(\d)=on', m.group(2)):
            bus.setdefault(int(line), []).append(m.group(1))
    return enables, bus


with tempfile.TemporaryDirectory(prefix='machfitr_lc4k ') as tmp:
    work = Path(tmp)
    checks = 0

    # The hand-written maps.
    maps = {'comb': (COMB, COMB_CFG), 'seq': (SEQ, SEQ_CFG), 'node': (NODE, NODE_CFG),
            'alow': (ALOW, ALOW_CFG), 'pre': (PRE, PRE_CFG), 'goe': (GOE, GOE_CFG)}
    jeds = {}
    for name, (body, config) in maps.items():
        jed = jeds[name] = fitted(work, name, 'lc4032v-tq48', body)
        (work / (name + '.cfg')).write_text(config)
        run('jededit', ['--config', name + '.cfg', '-o', name + '_ref.jed'], work)
        p = run('jedcompare', ['--sequential', jed.name, name + '_ref.jed'], work, ok=False)
        assert p.returncode == 0, (name, p.stdout + p.stderr)
        checks += 1

    # The buried nodes are macrocells of their own.
    nodes = re.findall(r'^NOTE NODES (\S+) :', jeds['node'].read_text(), re.M)
    assert sorted(nodes) == ['m', 'n'], nodes

    # From power-up: the active-low pins high, the preset registers low.
    shows = simulate(work, jeds['alow'], ['step'])
    assert all(shows[0][pin] == 'H' for pin in (3, 4, 7)), shows
    shows = simulate(work, jeds['pre'], ['step', 'set P46=1', 'step', 'set P46=0', 'clock P43'])
    assert [(s[3], s[4]) for s in shows] == [('L', 'L'), ('H', 'H'), ('L', 'L')], shows
    checks += 2

    # csim on active-low registers: the same signal values from the
    # equations and from the fitted map.
    p, output, jed = fit(work, 'csim', 'lc4032v-tq48', CSIM)
    assert p.returncode == 0 and jed.is_file(), output
    run('cupl', ['-a', 'csim.pld'], work)
    names = [name for name, _ in CSIM_COLUMNS]
    order = '%s, %%2, %s;\n' % (', '.join(names[:5]), ', '.join(names[5:]))
    (work / 'csim.si').write_text(HEADER.format(name='csim', device='lc4032v-tq48') +
                                  'ORDER: ' + order + 'VECTORS:\n' + CSIM_VECTORS)
    p = run('csim', ['-l', 'csim'], work, ok=False)
    assert p.returncode == 0, p.stdout + (work / 'csim.so').read_text()
    flip = str.maketrans('HL', 'LH')
    levels = ''
    for line in CSIM_VECTORS.splitlines():
        given, values = line[:9], line[11:]
        levels += given + '  ' + ''.join(v.translate(flip) if n in CSIM_LOW else v
                                         for n, v in zip(names[5:], values)) + '\n'
    pins = ['P%d' % pin for _, pin in CSIM_COLUMNS]
    (work / 'map').mkdir()
    (work / 'map' / 'csim.jed').write_bytes(jed.read_bytes())
    (work / 'map' / 'csim.si').write_text('ORDER: %s, %%2, %s;\nVECTORS:\n%s' % (
        ', '.join(pins[:5]), ', '.join(pins[5:]), levels))
    p = run('csim', ['-fl', '-u', str(library), 'csim'], work / 'map', ok=False)
    assert p.returncode == 0, p.stdout + (work / 'map' / 'csim.so').read_text()
    checks += 2

    # Each group of outputs that share an enable shares a global output
    # enable: the inputs their GOE pins (GOE2 and GOE3 on the LC4032), the
    # term an OE bus line, which one GLB drives.
    enables, bus = output_enables(work, jeds['goe'])
    goes = {group: {enables[pin] for pin in pins} for group, pins in GOE_GROUPS.items()}
    assert all(len(lines) == 1 for lines in goes.values()), goes
    assert goes['en'] | goes['en2'] == {'goe2', 'goe3'}, goes
    line, = goes['term']
    assert line in ('goe0', 'goe1') and len(bus.get(int(line[3]), [])) == 1, (goes, bus)
    checks += 1

    # The counter on every part.
    for seed, (device, (clock, given)) in enumerate(PARTS.items()):
        name = 'count%d' % seed
        jed = fitted(work, name, device, counter(clock, given, COUNT_T))
        pins = note_pins(jed)
        assert set(pins) == {'clk', *SIGNALS}, (device, pins)
        assert pins['clk'] == clock, (device, pins)
        if given:
            assert pins == dict(zip(SIGNALS, given), clk=clock), (device, pins)
        checks += step_counter(bindir, work, jed, pins, seed)

    # The same counter with D flip-flops is equivalent from power-up.
    for device in ('lc4064ze-tq100', 'lc4512v-tq176'):
        clock, given = PARTS[device]
        left = fitted(work, 'count_t', device, counter(clock, given, COUNT_T))
        right = fitted(work, 'count_d', device, counter(clock, given, COUNT_D))
        p = run('jedcompare', ['--sequential', left.name, right.name], work, ok=False)
        assert p.returncode == 0, (device, p.stdout + p.stderr)
        checks += 1

    # An output on a pin that is an input only.
    p, output, jed = fit(work, 'inonly', 'lc4128v-tq100',
                         'PIN 12 = a; PIN 23 = y;\ny = !a;\n')
    assert p.returncode != 0 and 'pin 23 is an input only' in output, output
    assert 'Fitter could not fit design' in output and not jed.exists(), output

print(f'PASS: {len(maps)} hand-written maps proved equal, {len(PARTS)} parts fitted and stepped, '
      f'D and T counters equivalent on 2 parts ({checks} checks)')
