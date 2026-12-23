#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, FuseCraft team
"""jedsim --equations: the logic of a fuse map read back as CUPL.

The round trip is the oracle: the --pld dump of a map is compiled by cupl
for the same device, and the new map must have the same fuses or be
proved equivalent by jedcompare (combinational, else --sequential).  It
runs over the tests/csim_jed designs, a design per family of the
jedcompare tests, further GAL/PAL/ATV designs and ATF150x maps of the
built-in fitter.  tests/jedsim/eq22.txt is the golden text of one
g22v10 design.

PLS devices (f155, f157, f159) round trip too: their JK storage is
dumped as D = J & !Q # !K & Q and the gates of the shared plane and the
complement array as intermediate variables, so the new map has other
fuses and is proved equivalent by jedcompare --sequential.

Not round tripped, and checked for that explicitly:
  - devices without a JEDEC decoder (ep300 ...) fail to load.
  - p64r32, p64r32pga: the clocks, enables and resets of four register
    banks are too many inputs for a sequential proof within the
    jedcompare limits. The dumped design must compile to a map whose
    own dump is the same.

    jedsim_equations.py BIN_DIR
"""
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent

# device, clock, inputs, combinational output, registered output
FAMILIES = [
    ('g16v8ms', 1, (2, 3, 4), 18, 17), ('g16v8', 1, (2, 3, 4), 18, 17),
    ('g20v8ms', 1, (2, 3, 4), 21, 20), ('g20v8mslcc', 2, (3, 4, 5), 25, 24),
    ('g22v10', 1, (2, 3, 4), 22, 23), ('g22v10lcc', 2, (3, 4, 5), 26, 27),
    ('p22v10', 1, (2, 3, 4), 22, 23),
    ('v750', 1, (2, 3, 4), 22, 23), ('v750b', 1, (2, 3, 4), 22, 23),
    ('v750c', 1, (2, 3, 4), 22, 23), ('v750cppk', 1, (2, 3, 4), 22, 23),
    ('v750clcc', 2, (3, 4, 5), 26, 27),
    # Pin 4 (PLCC 5) is the EXT power-down control, not a logic input.
    ('v750cext', 1, (2, 3, 5), 22, 23), ('v750cextlcc', 2, (3, 4, 6), 26, 27),
    ('v2500', 1, (2, 3), 5, 4), ('v2500b', 1, (2, 3), 5, 4), ('v2500c', 1, (2, 3), 5, 4),
    ('v2500clcc', 1, (2, 3), 6, 5),
    ('g24v10ms', 1, (2, 3, 4), 25, 26),
    ('g20xv10', 1, (2, 3, 4), 22, 23), ('g20xv10i', 1, (2, 3, 4), 22, 23),
    ('g20xv10f', 1, (2, 3, 4), 22, 23), ('g20xv10lcc', 2, (3, 4, 5), 26, 27),
    ('g26cv12', 1, (2, 3, 4), 26, 27), ('f18v8zd', 1, (2, 3, 4), 13, 12),
    ('p18v8', 1, (2, 3, 4), 18, 19), ('f16v8d', 1, (2, 3, 4), 18, 19),
    ('f20v8d', 1, (2, 3, 4), 21, 22), ('m16v8ar', 1, (2, 3, 4), 18, 19),
    ('g20ra10', 1, (2, 3, 4), 18, 17), ('g16v8h', 1, (2, 3, 4), 19, 15),
    ('g16vp8', 1, (2, 3, 4), 18, 17), ('g22v10i', 1, (2, 3, 4), 18, 17),
    ('f16v8', 1, (2, 3, 4), 18, 17), ('f20v8', 1, (2, 3, 4), 18, 17),
    ('p18cv8', 1, (2, 3, 4), 18, 17), ('p26v12', 1, (2, 3, 4), 18, 17),
    ('p20ra10', 1, (2, 3, 4), 18, 17), ('m16v8a', 1, (2, 3, 4), 18, 17),
    ('f18v8z', 1, (2, 3, 4), 18, 17), ('p32vx10', 1, (2, 3, 4), 18, 17),
    ('p16r4', 1, (2, 3, 4), 18, 17), ('p16l8', 1, (2, 3, 4), 18, 17),
    ('p20l8', 1, (2, 3, 4), 18, 17), ('p16p8', 1, (2, 3, 4), 18, 17),
    ('p10h8', 1, (2, 3, 4), 18, 17), ('p12l6', 1, (2, 3, 4), 18, 17),
    ('g18v10', 1, (2, 3, 4), 18, 17),
    # The combinational output's bank is bypassed.
    ('p32r16', 36, (11, 12, 13), 24, 4), ('p32r16lcc', 40, (12, 13, 14), 26, 4),
]

EXTRA = [
    ('v750c', 'pin 1=clk; pin 2=a; pin 3=en; pin 22=y; pin 23=q;\n'
              'q.d=a; q.ck=clk; q.oe=en; y=q.io & en;\n'),
    ('v750c', 'pin 1=clk; pin 2=a; pin 23=q;\npinnode 34=b; b.d=a; b.ck=clk; q=b;\n'),
    ('v750c', 'pin 1=clk; pin 2=a; pin 3=r; pin 23=q;\nq.d=a; q.ck=clk; q.ar=!r;\n'),
    ('v2500c', 'pin 1=clk; pin 2=a; pin 4=q;\npinnode 41=b; b.d=a; b.ck=clk; q=b;\n'),
    ('g20xv10', 'pin 1=clk; pin 2=a; pin 3=b; pin 4=c; pin 23=q;\nq.d = (a & b) $ c;\n'),
    ('g22v10', 'pin 1=clk; pin 2=a; pin 3=b; pin 4=c; pin 23=q; pin 22=r;\n'
               'q.d = a & b;\nr.d = q $ c;\nq.ar = a & c;\nq.sp = b & c;\n'),
    ('v5000', 'pin 4=le; pin 1=a; pin 6=p; pin 7=y;\ny = p.iol;\np = a;\n'),
]

# Registers on the PLS155 pins 14-17, PLS157 13-18 and PLS159 12-19.
PLS = [
    ('f155', "pin 1=clk; pin 2=a; pin 3=b; pin 15=q; pin 13=y;\n"
             "q.j = a & b; q.k = !a;\nq.ar = 'b'0; q.ap = 'b'0;\ny = a # q;\n"),
    ('f155', 'pin 1=clk; pin 2=a; pin 3=b; pin 4=c; pin 14=q0; pin 15=!q1; pin 12=y;\n'
             'q0.d = a & !q1 # b & c;\nq1.d = q0 $ c;\ny = q0 & q1 # !a;\nq0.ar = a & b & c;\n'),
    ('f155', 'pin 1=clk; pin 2=a; pin 3=b; pin 11=!oe; pin 16=q; pin 17=r;\n'
             'q.j = a; q.k = b;\nr.j = q & a; r.k = !q;\nq.ap = !a & !b;\n'),
    ('f157', 'pin 1=clk; pin 2=a; pin 3=b; pin 4=c; pin 13=q; pin 14=r; pin 12=y;\n'
             'q.j = a & !c; q.k = b;\nr.d = q # c;\ny = q & !r;\n'),
    ('f157', 'pin 1=clk; pin 2=a; pin 3=b; pin 15=q; pin 19=y;\n'
             'q.d = a $ b;\ny = q # a & b;\ny.oe = a;\n'),
    ('f159', 'pin 1=clk; pin 2=a; pin 3=b; pin 4=c; pin 12=q0; pin 13=q1; pin 19=q2;\n'
             'q0.j = a; q0.k = b;\nq1.d = q0 & c # !q0 & !c;\nq2.j = q0 & q1; q2.k = !a;\n'),
    ('f159', 'pin 1=clk; pin 2=a; pin 3=b; pin 11=!oe; pin 15=q;\nq.d = a & !b;\n'),
]

ATF = [
    ('f1502plcc44', 'pin 43=clk; pin 4=a; pin 5=b; pin 6=c; pin 8=q; pin 9=y; pin 11=z; '
                    'pin 12=w;\npinnode = n;\nfbx = !a # !b;\nn.d = a $ b; n.ck = clk;\n'
                    'q.d = n & a; q.ck = clk; q.ar = b; q.ap = c & a & !b; q.ce = c; '
                    'q.oe = a;\ny = q.io & b # n # fbx;\nz.l = a; z.le = b;\n'
                    'w.t = a; w.ck = !clk;\n'),
    ('f1502plcc44', 'pin 43=clk; pin 4=a; pin 5=b; pin 6=c; pin 8=!q; pin 9=y;\n'
                    'q.d = a & b # c & q; q.ck = clk;\ny = !(a & b & c) # q;\n'),
    ('f1504plcc44', 'pin 43=clk; pin 4=a; pin 8=q0; pin 9=q1; pin 11=q2;\n'
                    'q0.d = !q0; q1.d = q1 $ q0; q2.d = q2 $ (q1 & q0);\n'
                    '[q0..q2].ck = clk; [q0..q2].ar = a;\n'),
    ('f1508plcc84', 'pin 4=a; pin 5=b; pin 6=c; pin 8=y; pin 9=z;\n'
                    'y = a $ b $ c;\nz = (a # b) & (b # c) & (a # c);\n'),
    # Eight products: a cascade from the neighbouring macrocell.
    ('f1502plcc44', 'pin 4=a; pin 5=b; pin 6=c; pin 8=d; pin 9=e; pin 11=f; pin 12=y; '
                    'pin 14=z;\ny = a&b&c # a&!b&d # !a&e&f # b&c&!d # c&d&e # !c&!e&f '
                    '# a&!f&d # b&!e&!a;\nz = !(a & b # c & d # e & f);\n'),
    ('f1502plcc44', 'pin 2=clk; pin 5=a; pin 1=en; pin 4=q;\npinnode 605=m; pinnode 609=n;\n'
                    'm.d=a; n.d=m; q.d=n; m.ck=clk; n.ck=clk; q.ck=clk;\n'),
    ('f1502plcc44', 'pin 2=clk; pin 5=a; pin 6=b; pin 1=en; pin 4=q;\n'
                    'pinnode 605=m; m.d=a; m.ck=clk; q=m # b; q.oe=en;\n'),
    ('f1502plcc44', "pin 2=clk; pin 4=q;\nq.d='b'0; q.ck=clk;\n"),
    # Registers that power up 1 (active low), whose clear is the preset.
    ('f1504plcc44', 'pin 43=clk; pin 5=r; pin = ![q0..2];\nq0.d = !q0; q1.d = q1 $ q0; '
                    'q2.d = q2 $ (q1 & q0);\n[q0..2].ck = clk; [q0..2].ar = r;\n'),
]


def family_bodies(device, clock, inputs, y, q):
    """Designs from rich to plain; the first that compiles is used."""
    a, b = inputs[0], inputs[1]
    c = inputs[2] if len(inputs) > 2 else None
    head = 'pin %d=clk; pin %d=a; pin %d=b;%s pin %d=y; pin %d=!q;\n' % (
        clock, a, b, ' pin %d=c;' % c if c else '', y, q)
    cc = 'c' if c else 'b'
    ck = 'q.ck = clk;\n' if device.startswith('v') else ''
    rich = [
        'y = a & !b # %s & q;\ny.oe = a & !b;\nq.d = a $ q # b & %s;\n'
        'q.ar = a & b & %s;\nq.sp = !a & b;\n%s' % (cc, cc, cc, ck),
        'y = a & !b # %s & q;\ny.oe = a & !b;\nq.d = a & !q # b & %s;\n'
        'q.ar = a & b & %s;\n%s' % (cc, cc, cc, ck),
        'y = a & !b # %s & q;\ny.oe = a & !b;\nq.d = a & !q # b & %s;\n%s' % (cc, cc, ck),
        'y = a & !b # %s & q;\nq.d = a & !q # b & %s;\n%s' % (cc, cc, ck),
        'y = a & !b # %s;\nq.d = a & !b;\n%s' % (cc, ck),
    ]
    for body in rich:
        yield head + body
    # Combinational only.
    yield head.replace(' pin %d=!q;' % q, '') + 'y = a & !b # %s;\ny.oe = a # b;\n' % cc
    yield head.replace(' pin %d=!q;' % q, '') + 'y = a & !b # %s;\n' % cc


class Runner:
    def __init__(self, bindir, library, root):
        self.bindir = bindir
        self.library = library
        self.root = root
        empty = root / 'nofitters'
        empty.mkdir()
        self.env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent),
                        FUSECRAFT_FIT150X_MODE='extended', FITTERDIR=str(empty))
        self.env.pop('LIBCUPL', None)
        self.env.pop('FUSECRAFT_FITTERS', None)
        self.checks = 0
        self.serial = 0

    def run(self, tool, args, cwd, code=0, timeout=300):
        suffix = '.exe' if os.name == 'nt' else ''
        result = subprocess.run([str(self.bindir / (tool + suffix)), *map(str, args)], cwd=cwd,
                                env=self.env, capture_output=True, text=True, timeout=timeout)
        text = result.stdout + result.stderr
        if code is not None:
            assert result.returncode == code, (tool, args, result.returncode, text[-3000:])
        self.checks += 1
        return result

    def directory(self, label):
        self.serial += 1
        work = self.root / ('%03d-%s' % (self.serial, label))
        work.mkdir()
        return work

    def compile(self, device, body, label, options='-jxm1'):
        """The map of a design, or None if cupl rejects it for the device."""
        work = self.directory(label)
        (work / 'd.pld').write_text('Name d; Device %s;\n%s' % (device, body))
        result = self.run('cupl', [options, '-u', self.library, 'd.pld'], work, code=None)
        return work / 'd.jed' if result.returncode == 0 else None

    def dump(self, jed, *options, code=0):
        return self.run('jedsim', ['-u', self.library, '--equations', *options, jed],
                        jed.parent, code=code)

    def roundtrip(self, jed, label, names=True):
        """Dump, recompile and compare; returns how the maps agree."""
        source = self.dump(jed, '--pld', *([] if names else ['--no-names'])).stdout
        name = re.search(r'^Name\s+(\w+);', source, re.M).group(1)
        work = self.directory('rt-' + label)
        (work / (name + '.pld')).write_text(source)
        result = self.run('cupl', ['-jxm1', '-u', self.library, name + '.pld'], work,
                          code=None)
        assert result.returncode == 0, (label, result.stdout[-2000:], source)
        copy = work / (name + '.jed')
        if self.run('jedinspect', ['--diff', copy, '--limit', 0, jed], work,
                    code=None).returncode == 0:
            return 'fuses'
        result = self.run('jedcompare', ['-u', self.library, jed, copy], work, code=None)
        if result.returncode == 0:
            return 'combinational'
        result = self.run('jedcompare', ['-u', self.library, '--sequential', jed, copy], work,
                          code=None)
        assert result.returncode == 0, (label, result.stdout[-2000:], source)
        assert 'Equivalent:' in result.stdout, result.stdout
        return 'sequential'


def golden(runner):
    work = runner.directory('golden')
    shutil.copy(ROOT / 'tests' / 'jedsim' / 'eq22.pld', work)
    runner.run('cupl', ['-jxm1', '-u', runner.library, 'eq22.pld'], work)
    jed = work / 'eq22.jed'
    text = runner.dump(jed).stdout
    expected = (ROOT / 'tests' / 'jedsim' / 'eq22.txt').read_text()
    assert text == expected, text
    # Without the .pld names the pins are P<n> and none is active low.
    plain = runner.dump(jed, '--no-names').stdout
    assert 'P22.d  =>' in plain and '!' not in plain.split('Expanded')[0], plain
    description = json.loads(runner.dump(jed, '--json').stdout)
    assert description['device'] == 'g22v10' and description['name'] == 'eq22'
    pins = {s['name']: s for s in description['signals'] if not s['ext']}
    assert pins['q1']['low'] and pins['rst']['low'] and pins['q1']['role'] == 'registered'
    q0 = [e for e in description['equations'] if e['signal'] == 'q0' and e['ext'] == 'd']
    assert q0 and q0[0]['clock'] == 'clk', q0
    assert q0[0]['groups'] == [[{'literals': ['a', '!q0'], 'shared': False},
                                {'literals': ['b', 'q1'], 'shared': False}]], q0
    sp = [e for e in description['equations'] if e['ext'] == 'sp']
    assert len(sp) == 2 and all(e['groups'][0][0]['shared'] for e in sp), sp
    for names in (True, False):
        assert runner.roundtrip(jed, 'eq22', names) in ('fuses', 'sequential')
    # Usage and load errors.
    runner.run('jedsim', ['--pld', jed], work, code=2)
    runner.run('jedsim', ['--equations', '-e', 'step', jed], work, code=2)
    runner.run('jedsim', ['--equations', '--pld', '--json', jed], work, code=2)
    runner.run('jedsim', ['--equations', work / 'missing.jed'], work, code=2)


def csim_designs(runner):
    count = 0
    for pld in sorted((ROOT / 'tests' / 'csim_jed').glob('*.pld')):
        work = runner.directory('csim-' + pld.stem)
        for f in pld.parent.iterdir():
            if f.suffix.lower() == '.inc':
                shutil.copy(f, work)
        shutil.copy(pld, work)
        runner.run('cupl', ['-jxm4', '-u', runner.library, pld.name], work)
        for names in (True, False):
            runner.roundtrip(work / (pld.stem + '.jed'), pld.stem, names)
        count += 1
    return count


def families(runner):
    covered = []
    for device, clock, inputs, y, q in FAMILIES:
        for k, body in enumerate(family_bodies(device, clock, inputs, y, q)):
            jed = runner.compile(device, body, '%s-%d' % (device, k))
            if jed:
                runner.roundtrip(jed, device, names=k % 2 == 0)
                covered.append(device)
                break
        else:
            raise AssertionError('no design compiles for ' + device)
    for k, (device, body) in enumerate(EXTRA):
        jed = runner.compile(device, body, 'extra-%d' % k)
        assert jed, (device, body)
        for names in (True, False):
            runner.roundtrip(jed, 'extra-%d' % k, names)
        covered.append(device)
    return covered


def atf(runner):
    maps = []
    for k, (device, body) in enumerate(ATF):
        jed = runner.compile(device, body, 'atf-%d' % k)
        assert jed, (device, body)
        # The fitter may move pins, so the .pld names need not fit.
        runner.roundtrip(jed, 'atf-%d' % k, names=False)
        maps.append(jed)
    text = runner.dump(maps[0], '--no-names').stdout
    for item in ('.ar  =>', '.ap  =>', '.ce  =>', '.l  =>', '.le  =>', '.io', ' node',
                 '.ck  =>\n    !P'):
        assert item in text, (item, text)
    return len(ATF)


def pls(runner):
    """PLS maps round trip through D storage and intermediate variables."""
    maps = []
    for k, (device, body) in enumerate(PLS):
        jed = runner.compile(device, body, 'pls-%d' % k)
        assert jed, (device, body)
        for names in (True, False):
            assert runner.roundtrip(jed, 'pls-%d' % k, names) == 'sequential', (device, body)
        maps.append(jed)
    jed = maps[0]
    text = runner.dump(jed).stdout
    assert re.search(r'^!?q\.d  =>  /\* JK flip-flop as D = J & !Q # !K & Q; clock: clk \*/$',
                     text, re.M), text
    assert re.search(r'^y  =>\n    a\n  # q$', text, re.M), text
    # Unused cells of the PLS are not listed, and its gates are not nodes.
    assert 'P6' not in text and ' node' not in text, text
    source = runner.dump(jed, '--pld').stdout
    assert 'Pinnode' not in source and re.search(r'^P\d+ = ', source, re.M), source
    return len(PLS)


def skipped(runner):
    """The cases that cannot round trip are known, not silently lost."""
    for device, pins in (('p64r32', 'pin 73=clk; pin 1=a; pin 2=b; pin 3=c; pin 29=y; pin 71=!q;'),
                         ('p64r32pga', 'pin 76=clk; pin 1=a; pin 2=b; pin 84=c; pin 30=y; '
                                       'pin 74=!q;')):
        jed = runner.compile(device, pins + '\ny = a & !b # c & q;\nq.d = a & !q # b & c;\n',
                             device)
        source = runner.dump(jed, '--pld').stdout
        work = runner.directory(device + '-rt')
        (work / 'e.pld').write_text(source)
        runner.run('cupl', ['-jxm1', '-u', runner.library, 'e.pld'], work)
        assert runner.dump(work / 'd.jed', '--no-names').stdout == \
            runner.dump(jed, '--no-names').stdout, source
        result = runner.run('jedcompare', ['-u', runner.library, '--sequential', jed,
                                           work / 'd.jed'], work, code=2)
        assert 'limit' in result.stderr, result.stderr
    for device in ('ep300',):
        jed = runner.compile(device, 'pin 1=clk; pin 2=a; pin 3=b; pin 18=y;\ny = a & b;\n',
                             device)
        assert jed, device
        out = runner.dump(jed, code=2).stderr
        assert 'no supported device' in out, out


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    if not library.is_file():
        print('SKIP: device library is required')
        return 77
    with tempfile.TemporaryDirectory(prefix='jedsim-eq-') as temp:
        runner = Runner(bindir, library, Path(temp))
        golden(runner)
        designs = csim_designs(runner)
        covered = families(runner)
        maps = atf(runner)
        plsmaps = pls(runner)
        skipped(runner)
    print('jedsim --equations: %d csim_jed designs, %d devices (%s), %d ATF150x maps, '
          '%d PLS maps; %d checks passed' % (designs, len(set(covered)),
                                             ' '.join(sorted(set(covered))), maps, plsmaps,
                                             runner.checks))
    return 0


if __name__ == '__main__':
    sys.exit(main())
