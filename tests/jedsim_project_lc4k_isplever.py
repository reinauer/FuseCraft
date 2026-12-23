#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""jedsim --project --format=abel for ispMACH 4000: an ispLEVER Classic project.

Designs fitted by cupl -j and machfitr are read back into ispLEVER
Classic 2.1 ABEL projects: recovered.abl (ABEL without pin numbers or a
device line), recovered.lct (the part, its parent constraint file, the
pin locations, the pad settings, the power-up levels and the global
options) and a project.json whose steps are the ispLEVER flow ending
in lpf4k with the device template of the part. The checks read the
files; ispLEVER is not needed. validate.py runs the steps through
FUSECRAFT_ISPLEVER; without it the result is INCONCLUSIVE, and a stand-in
whose lpf4k copies the original map checks the rest of the flow.

Usage: jedsim_project_lc4k_isplever.py <bindir>
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

SMALL = """Name small; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;
Device %s;
pin = a; pin = b; pin = c; pin = clk;
pin = y; pin = z; pin = q;
y = a $ b $ c;
z = (a # b) & (b # c);
q.d = a & !q; q.ck = clk;
"""
# An active-low register: ABEL names it by the level of its pin.
LOW = """Name low; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;
Device lc4032v-tq44;
pin 2 = clk; pin 3 = a; pin 4 = b; pin 14 = !q; pin 15 = y;
q.d = a & b; q.ck = clk; q.ar = b & !a;
y = q & a;
"""
# A buried toggle register: jedinspect --config and jededit turn on the
# inverter before its T input.
TOGGLE = """Name tog; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;
Device lc4032v-tq44;
pin = clk; pin = a; pin = b; pin = c; pin = d; pin = y;
pinnode = n;
n.t = !(a & b & c & d); n.ck = clk;
y = n & a;
"""
# A counter: jedinspect --config and jededit route product term 0 of
# one register to the XOR of its cell.
COUNTER = """Name cnt; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;
Device lc4032v-tq44;
pin = clk; pin = e; pin = [q0..3];
q0.d = q0 $ e; q1.d = q1 $ (e & q0); q2.d = q2 $ (e & q0 & q1); q3.d = q3 $ (e & q0 & q1 & q2);
[q0..3].ck = clk;
"""
FILES = {'original.jed', 'project.json', 'recovered.abl', 'recovered.lct', 'validate.py'}
# A sum of 17 minterms of even parity: no two merge.
WIDE = """Name wide; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;
Device lc4064v-tq100;
pin = a; pin = b; pin = c; pin = d; pin = e; pin = f; pin = y;
y = %s;
"""

PROGRAMS = ['ahdl2blf', 'mblifopt', 'mblflink', 'impsrc', 'abelvci', 'mblifopt', 'abelvci', 'mdiofft',
            'abelvci', 'prefit', 'lpf4k']
# A stand-in for the steps, called through a wrapper with the program
# name first: lpf4k "fits" recovered.jed as a copy of the original.
FAKE = """import shutil, sys
from pathlib import Path
args = sys.argv[1:]
assert args[0] in %r, args
assert Path('recovered.abl').is_file() and Path('recovered.lct').is_file()
if args[0] == 'lpf4k':
    assert args[args.index('-lci') + 1] == 'recovered.lct'
    shutil.copy('original.jed', 'recovered.jed')
""" % (sorted(set(PROGRAMS)),)

checks = 0


def check(ok, what):
    global checks
    assert ok, what
    checks += 1


class Tools:
    def __init__(self, bindir, root):
        self.bindir = bindir
        self.env = dict(os.environ, LIBCUPL=str(bindir.parent / 'share/fusecraft/fusecraft.dl'))
        for key in ('FUSECRAFT_SHARE', 'FUSECRAFT_FITTERS', 'FITTERDIR'):
            self.env.pop(key, None)
        self.root = root
        self.serial = 0

    def run(self, tool, args, cwd, code=0):
        suffix = '.exe' if os.name == 'nt' else ''
        p = subprocess.run([str(self.bindir / (tool + suffix)), *map(str, args)], cwd=cwd, env=self.env,
                           capture_output=True, text=True, timeout=900)
        check(p.returncode == code, (tool, args, p.returncode, (p.stdout + p.stderr)[-3000:]))
        return p

    def fit(self, text, label, lci=None, extra=()):
        self.serial += 1
        work = self.root / f'{self.serial:03d}-{label}'
        work.mkdir()
        name = re.search(r'(?im)^\s*Name\s+(\w+)', text).group(1)
        (work / f'{name}.pld').write_text(text)
        self.run('cupl', ['-jxm1', f'{name}.pld'], work)
        if lci is not None or extra:
            args = [f'{name}.pla', *extra]
            if lci is not None:
                (work / 'design.lci').write_text(lci)
                args += ['-lci', 'design.lci']
            self.run('machfitr', args, work)
        return work / f'{name}.jed'

    def project(self, jed, label, args=(), code=0):
        dest = self.root / f'project {label}'
        p = self.run('jedsim', [*args, '--project', dest, '--format=abel', jed], self.root, code=code)
        if code:
            return dest, p
        check(set(x.name for x in dest.iterdir()) == FILES, sorted(x.name for x in dest.iterdir()))
        return dest, json.loads((dest / 'project.json').read_text())


# LC4256ZE: A2 (pin 130) shows TIMEROUT (the feedback of F15), A4 (pin
# 131) toggles on OSCOUT (C15); C15 and F15 pass pins 132 and 133 to
# DYNOSCDIS and TIMERRES when the map lets them stop the oscillator and
# reset the timer.
OSC = """device LC4256ZE-TN144
fill pt 0
global %s
mc A2 func=comb cluster=self invert=off
pt A2 0 F15
io A2 orp=0 oe=on
mc A4 func=t clock=pt1 cluster=self invert=on
pt A4 1 C15
io A4 orp=0 oe=on
mc C15 func=comb cluster=self invert=off
pt C15 0 A6.pin
mc F15 func=comb cluster=self invert=off
pt F15 0 A8.pin
"""


def section(lct, name):
    m = re.search(r'(?ms)^\[' + re.escape(name) + r'\]\n(.*?)(?=^\[|\Z)', lct)
    return m.group(1) if m else ''


def main(bindir, root):
    t = Tools(bindir, root)
    # Part, package, template and parent of each series.
    for entry, part, package, template, parent in [
            ('lc4032v-tq44', 'LC4032V-75T44C', '44TQFP', 'm4s_32_30', 'lc4k32v.lci'),
            ('lc4064c-tq100', 'LC4064C-75T100C', '100TQFP', 'm4s_64_64', 'lc4k64c.lci'),
            ('lc4128v-tq144', 'LC4128V-75T144C', '144TQFP', 'm4s_128_96', 'lc4k128v.lci'),
            ('lc4064ze-tq48', 'LC4064ZE-7TN48C', '48TQFP', 'm4e_64_32', 'lc4k64e.lci')]:
        jed = t.fit(SMALL % entry, entry)
        dest, manifest = t.project(jed, entry)
        check(manifest['family'] == 'ispmach4000' and manifest['toolchain'] == 'isplever', manifest)
        check(manifest['part'] == part and manifest['target'] == 'isplever-abel', manifest)
        check([s[0] for s in manifest['steps']] == PROGRAMS, manifest['steps'])
        fit = manifest['steps'][-1]
        check(fit[fit.index('-d') + 1] == template, fit)
        check(manifest['output'] == 'recovered.jed' and manifest['source'] == 'recovered.abl', manifest)
        check(manifest['not carried'] == [], manifest)
        # machfitr writes no part number with a speed grade.
        check(any('names no speed grade' in w for w in manifest['warnings']), manifest)
        abl = (dest / 'recovered.abl').read_text()
        lct = (dest / 'recovered.lct').read_text()
        check(not re.search(r'(?im)^\s*\w+\s+device\b', abl), abl)
        check(re.search(r'(?m)\bpin\b', abl) and not re.search(r'\bpin\s+\d', abl), abl)
        check(f'PartNumber = {part};' in lct and f'Package = {package};' in lct, lct)
        check(f'Parent = {parent};' in lct, lct)
        # Every pin of the ABEL is located at its pin of the map.
        pins = set(re.findall(r'(?m)^\s*(\w+)\s+pin\b', abl))
        located = dict(re.findall(r'(?m)^(\w+) = pin, (\w+), -, -, -;$', section(lct, 'Location Assignments')))
        check(pins and set(located) == pins, (pins, located))
        check(section(lct, 'Register Powerup').strip().startswith('RESET = '), lct)

    # Pad settings, the zero hold time and the 56-ball ZC template.
    lci = """[PULLUP]
Default = DOWN;
[SLEWRATE]
SLOW = y, q;
FAST = z;
[IO TYPES]
q = LVCMOS33_OD;
a = LVCMOS33;
"""
    jed = t.fit(SMALL % 'lc4032v-tq44', 'pads', lci, ['-sh'])
    dest, manifest = t.project(jed, 'pads')
    check(manifest['not carried'] == [], manifest)
    lct = (dest / 'recovered.lct').read_text()
    check('Zero_hold_time = Yes;' in lct and 'Default = DOWN;' in section(lct, 'Pullup'), lct)
    check(len(re.findall(r'\w+', section(lct, 'SLEWRATE').split('SLOW = ')[1].split(';')[0])) == 2, lct)
    types = section(lct, 'IO TYPES')
    check(types.count('LVCMOS33_OD, PIN') == 1 and types.count('LVCMOS33, PIN') == 1, types)
    jed = t.fit(SMALL % 'lc4064ze-tq48', 'ze', """[PULLUP]
a = UP;
b = HOLD;
c = OFF;
y = DOWN;
""")
    dest, manifest = t.project(jed, 'ze')
    check(manifest['not carried'] == [], manifest)
    pull = section((dest / 'recovered.lct').read_text(), 'Pullup')
    check(all(re.search(r'(?m)^%s = ' % k, pull) for k in ('UP', 'HOLD', 'OFF', 'DOWN')), pull)
    jed = t.fit(SMALL % 'lc4032zc-tq48', 'bga', extra=['-dev', 'LC4032ZC-M56'])
    dest, manifest = t.project(jed, 'bga')
    fit = manifest['steps'][-1]
    check(fit[fit.index('-d') + 1] == 'm4z_32_32s' and manifest['part'] == 'LC4032ZC-75M56C', manifest)
    # Balls name the locations of a grid array.
    located = re.findall(r'(?m)^\w+ = pin, (\w+), ', (dest / 'recovered.lct').read_text())
    check(located and all(re.fullmatch(r'[A-Z]+\d+', b) for b in located), located)
    # -d with a speed grade and temperature range names the part.
    jed = t.fit(SMALL % 'lc4064c-tq100', 'speed')
    dest, manifest = t.project(jed, 'speed', ['-d', 'LC4064C-5T100I'])
    check(manifest['part'] == 'LC4064C-5T100I', manifest)
    check(not any('speed grade' in w for w in manifest['warnings']), manifest)
    lct = (dest / 'recovered.lct').read_text()
    check('Speed = -5;' in lct and 'Operating_condition = IND;' in lct, lct)

    # Max_PTerm_Split = 16 only for a map with a sum of more than 16 terms.
    check('Max_PTerm_Split' not in lct, lct)
    terms = [' & '.join(('' if (n >> k) & 1 else '!') + v for k, v in enumerate('abcdef'))
             for n in range(64) if bin(n).count('1') % 2 == 0][:17]
    jed = t.fit(WIDE % '\n  # '.join(terms), 'wide')
    dest, manifest = t.project(jed, 'wide')
    check('Max_PTerm_Split = 16;' in section((dest / 'recovered.lct').read_text(), 'Global Constraints'),
          (dest / 'recovered.abl').read_text())

    # The active-low register is written by its pin level.
    jed = t.fit(LOW, 'low')
    dest, manifest = t.project(jed, 'low')
    abl = (dest / 'recovered.abl').read_text()
    check("'reg,buffer'" in abl and not any('!' in l for l in re.findall(r'(?m)^.*\bpin\b.*$', abl)), abl)

    # A complemented T input is the complement of its sum.
    jed = t.fit(TOGGLE, 'toggle')
    cfg = t.run('jedinspect', ['--config', jed], root).stdout
    mc = re.search(r'(?m)^mc (\w+) xor=off invert=off (.*)func=t ', cfg)
    check(mc, cfg)
    (root / 'toggle.cfg').write_text(cfg.replace(mc.group(0), mc.group(0).replace('invert=off', 'invert=on')))
    t.run('jededit', ['--config', 'toggle.cfg', '-o', 'toggle.jed'], root)
    dest, manifest = t.project(root / 'toggle.jed', 'toggle')
    abl = (dest / 'recovered.abl').read_text()
    check(re.search(r'(?m)^  %s_M%s\.T = !\(!P\d+$' % (mc.group(1)[0], mc.group(1)[1:]), abl) and
          re.search(r'(?m)^ +# !P\d+\);$', abl) and not re.search(r'(?m)^  !\w+\.T ', abl), abl)

    # A register that uses the XOR of its cell is declared 'xor' (ispLEVER
    # keeps the XOR then); the others are not.
    jed = t.fit(COUNTER, 'counter')
    cfg = t.run('jedinspect', ['--config', jed], root).stdout
    cells = [c for c in re.findall(r'(?m)^mc (\w+) xor=off .*func=d ', cfg)
             if len(re.findall(r'(?m)^pt %s \d+ (?!0$)' % c, cfg)) >= 2]
    check(cells, cfg)
    (root / 'counter.cfg').write_text(cfg.replace(f'mc {cells[0]} xor=off ', f'mc {cells[0]} xor=pt0 '))
    t.run('jededit', ['--config', 'counter.cfg', '-o', 'counter.jed'], root)
    dest, manifest = t.project(root / 'counter.jed', 'counter')
    abl = (dest / 'recovered.abl').read_text()
    xor = re.findall(r"(?m)^  (\w+) pin istype 'reg,buffer,xor';$", abl)
    check(len(xor) == 1 and len(re.findall(r"(?m)^  \w+ pin istype 'reg,buffer';$", abl)) == 3, abl)
    check(re.search(r'(?m)^  %s := \(' % xor[0], abl) and re.search(r'(?m)^ +\$ \(', abl), abl)
    # ... and its project keeps the D register: D/T synthesis off.
    check('DT_Synthesis = No;' in section((dest / 'recovered.lct').read_text(), 'Global Constraints'), dest)
    dest, manifest = t.project(jed, 'counter-plain')
    check('DT_Synthesis' not in (dest / 'recovered.lct').read_text(), dest)

    # The ZE oscillator and timer: an OSCTIMER instance with the divider of
    # the map, its inputs driven by the map or held at 0.
    for label, osc, driven in [
            ('osc', 'oscen=dynamic oscreset=reset oscout=on timerout=on timerdiv=1048576', True),
            ('osc-on', 'oscen=on oscreset=free oscout=on timerout=on timerdiv=1048576', False)]:
        (root / f'{label}.cfg').write_text(OSC % osc)
        t.run('jededit', ['--config', f'{label}.cfg', '-o', f'{label}.jed'], root)
        dest, manifest = t.project(root / f'{label}.jed', label)
        check(manifest['part'] == 'LC4256ZE-7TN144C' and manifest['not carried'] == [], manifest)
        abl = (dest / 'recovered.abl').read_text()
        check("library 'lattice';" in abl and 'OSCTIMER external (DYNOSCDIS, TIMERRES -> OSCOUT, TIMEROUT);'
              in abl and 'osc_timer functional_block OSCTIMER;' in abl, abl)
        check('osc_timer.TIMEROUT, 1048576);' in abl, abl)
        # A pin that only repeats TIMEROUT reads it through a node (lpf4k
        # would keep the pin in the block of the timer); the clock reads
        # OSCOUT directly.
        check(re.search(r'(?m)^  osc_timer_TIMEROUT = osc_timer\.TIMEROUT;$', abl) and
              re.search(r"(?m)^  osc_timer_TIMEROUT node istype 'com';$", abl) and
              re.search(r'(?m)^  P130 = osc_timer_TIMEROUT;$', abl) and
              re.search(r'(?m)^  P131\.CLK = osc_timer\.OSCOUT;$', abl) and 'osc_timer_OSCOUT' not in abl, abl)
        check(not re.search(r'(?m)^\s*(OSCOUT|TIMEROUT|DYNOSCDIS|TIMERRES)\s+node', abl), abl)
        held = re.findall(r'(?m)^  osc_timer\.(DYNOSCDIS|TIMERRES) = (\w+);$', abl)
        check(held == ([('DYNOSCDIS', 'P132'), ('TIMERRES', 'P133')] if driven else
                       [('DYNOSCDIS', '0'), ('TIMERRES', '0')]), (held, abl))
        check('Node_collapse = No;' in section((dest / 'recovered.lct').read_text(), 'Global Constraints'),
              dest)

    # Without --format=abel an ispMACH 4000 project stays CUPL; another
    # format is refused.
    p = t.run('jedsim', ['--project', root / 'vhdl', '--format=vhdl', jed], root, code=2)
    check('--format=abel' in p.stderr, p.stderr)

    # validate.py: INCONCLUSIVE without ispLEVER, PASS with a stand-in.
    jed = t.fit(SMALL % 'lc4032v-tq44', 'validate')
    dest, manifest = t.project(jed, 'validate')
    path = [d for d in os.environ.get('PATH', '').split(os.pathsep)
            if d and not any((Path(d) / n).exists() for n in ('ahdl2blf', 'ahdl2blf.exe'))]
    env = dict(os.environ, PATH=os.pathsep.join(path), FUSECRAFT_BIN=str(bindir))
    env.pop('FUSECRAFT_ISPLEVER', None)

    def validate(code):
        p = subprocess.run([sys.executable, str(dest / 'validate.py')], cwd=str(root), env=env,
                           capture_output=True, text=True, timeout=600)
        check(p.returncode == code, (p.returncode, p.stdout, p.stderr))
        return p.stdout.strip()

    out = validate(2)
    check(out.startswith('INCONCLUSIVE: ispLEVER Classic not available: ahdl2blf not found; '
                         'set FUSECRAFT_ISPLEVER'), out)
    fake = root / 'fake_isplever.py'
    fake.write_text(FAKE)
    env['FUSECRAFT_ISPLEVER'] = f'{sys.executable} {fake}'
    out = validate(0)
    check(out.startswith('PASS: recovered.jed is equivalent'), out)
    print(f'{checks} checks')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    if not (Path(sys.argv[1]) / ('machfitr' + ('.exe' if os.name == 'nt' else ''))).is_file():
        print('machfitr was not built')
        sys.exit(77)
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(sys.argv[1]).resolve(), Path(tmp))
