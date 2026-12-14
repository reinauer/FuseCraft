#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""cupl -j fits ispMACH 4000 designs with machfitr, and they behave as designed.

Reference maps: designs for lc4032v-tq48 whose fuse maps are also written
by hand as configurations (jededit --config, macrocell by macrocell).
jedcompare --sequential proves the fitted map equivalent to the
hand-written one from power-up: combinational logic with an XOR and a
complemented sum, an output with a term output enable and its pin read
back (also while it is disabled); a D and a T flip-flop with reset, a
latch, a clock enable and a register on the falling clock edge.

A counter design on lc4032b-tq44, la4064zc-tq48, lc4064ze-tq100 (its
enable on the dedicated input pin 12) and lc4128v-tq144 (no pin given
but the clock: the fitter places them, NOTE PINS names them): a 4-bit
T flip-flop counter with enable and asynchronous reset, its terminal
count on a tristate output, a register with an asynchronous preset, a
toggle register with clock enable, a bidirectional pin and logic that
reads it back. jedsim steps every fuse map through 120 random clock
cycles and every output level is compared with a model of the design
written here. The pins the design gives are the pins of the map. The
counter written with D flip-flops instead is proved equivalent from
power-up (jedcompare --sequential) on lc4064ze-tq100.

machfitr refuses an output on a pin whose I/O cell drives no pad
(lc4128v-tq100 pin 23) and cupl reports the failed fit. The LC4256 is
fitted when machfitr supports it, else refused with a message saying so.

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


with tempfile.TemporaryDirectory(prefix='machfitr_lc4k ') as tmp:
    work = Path(tmp)
    checks = 0

    # The hand-written maps.
    for name, body, config, options in (('comb', COMB, COMB_CFG, ['--sequential']),
                                        ('seq', SEQ, SEQ_CFG, ['--sequential'])):
        jed = fitted(work, name, 'lc4032v-tq48', body)
        (work / (name + '.cfg')).write_text(config)
        run('jededit', ['--config', name + '.cfg', '-o', name + '_ref.jed'], work)
        p = run('jedcompare', [*options, jed.name, name + '_ref.jed'], work, ok=False)
        assert p.returncode == 0, (name, p.stdout + p.stderr)
        checks += 1

    # The counter on four parts.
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
    clock, given = PARTS['lc4064ze-tq100']
    left = fitted(work, 'count_t', 'lc4064ze-tq100', counter(clock, given, COUNT_T))
    right = fitted(work, 'count_d', 'lc4064ze-tq100', counter(clock, given, COUNT_D))
    p = run('jedcompare', ['--sequential', left.name, right.name], work, ok=False)
    assert p.returncode == 0, p.stdout + p.stderr
    checks += 1

    # An output on a pin that is an input only.
    p, output, jed = fit(work, 'inonly', 'lc4128v-tq100',
                         'PIN 12 = a; PIN 23 = y;\ny = !a;\n')
    assert p.returncode != 0 and 'pin 23 is an input only' in output, output
    assert 'Fitter could not fit design' in output and not jed.exists(), output

    # The LC4256: fitted once machfitr supports it.
    p, output, jed = fit(work, 'big', 'lc4256v-tq100', 'PIN 14 = a; PIN 15 = b; PIN 16 = y;\ny = a & b;\n')
    if p.returncode == 0:
        pins = note_pins(jed)
        run('jedsim', ['--no-names', '-e', 'set P%d=1 P%d=1; step; set P%d=0; step' %
                       (pins['a'], pins['b'], pins['b']), jed.name], work)
        big = 'fitted'
    else:
        assert 'not supported yet' in output and 'Fitter could not fit design' in output, output
        assert not jed.exists()
        big = 'refused'

print(f'PASS: 2 hand-written maps proved equal, {len(PARTS)} parts fitted and stepped '
      f'({checks} checks), D and T counters equivalent, LC4256 {big}')
