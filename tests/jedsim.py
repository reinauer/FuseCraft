#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, FuseCraft team
"""jedsim: the stepper against csim -f.

Every tests/csim_jed design is compiled, its .si vectors are simulated
with csim -f, and the vector lines of the listing become jedsim v lines
(pin levels, one column per used pin): jedsim must give the same output
levels and the same number of differing expectations.  Further cases
check preload, X propagation, an unstable latch, an ATF150x map, bad
pin names, -e and the exit status.

    jedsim.py BIN_DIR
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from csim_jed import (Unsupported, doc_pins, expand_random, order_columns,  # noqa: E402
                      pld_pins, read_text, split_si, vector_lines)

ROOT = Path(__file__).resolve().parent.parent
SWAP = {'0': '1', '1': '0', 'L': 'H', 'H': 'L', 'C': 'K', 'K': 'C'}


class Runner:
    def __init__(self, bindir, library):
        self.bindir = bindir
        self.library = library
        self.env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
        self.env.pop('LIBCUPL', None)
        self.env.pop('FUSECRAFT_FITTERS', None)
        self.checks = 0

    def run(self, tool, args, cwd, code=0, stdin=None, timeout=120):
        suffix = '.exe' if os.name == 'nt' else ''
        result = subprocess.run([str(self.bindir / (tool + suffix)), *map(str, args)], cwd=cwd,
                                env=self.env, input=stdin, capture_output=True, text=True,
                                timeout=timeout)
        text = result.stdout + result.stderr
        if code is not None:
            assert result.returncode == code, (tool, args, result.returncode, text[-3000:])
        self.checks += 1
        return result

    def jedsim(self, jed, script, *options, code=0, cwd=None):
        return self.run('jedsim', ['-u', self.library, *options, jed], cwd or jed.parent,
                        code=code, stdin=script)


def columns_of(runner, jed):
    """The v-line columns of jedsim: [(pin, is_output)]."""
    out = runner.jedsim(jed, 'help\n', '--no-names').stdout
    m = re.search(r'^columns:(.*)$', out, re.M)
    assert m, out
    return [(int(c[1:].split('(')[0]), c.endswith('(out)')) for c in m.group(1).split()]


LINE = re.compile(r'^#(\d+)  in:(.*?) \| out:(.*)$')


def outputs(line):
    m = LINE.match(line)
    assert m, line
    return dict(item.split('=') for item in m.group(3).split())


def vector_cases(runner, root):
    """The csim_jed designs: csim -f is the oracle."""
    designs = 0
    for pld in sorted((ROOT / 'tests' / 'csim_jed').glob('*.pld')):
        si = pld.with_suffix('.si')
        if not si.is_file():
            continue
        base = pld.stem
        work = root / ('vectors-' + base)
        work.mkdir()
        for f in pld.parent.iterdir():
            if f.suffix.lower() == '.inc':
                shutil.copy(f, work)
        shutil.copy(pld, work / (base + '.pld'))
        si_text = expand_random(read_text(si), base)
        (work / (base + '.si')).write_text(si_text)
        runner.run('cupl', ['-jxm4', '-u', runner.library, base + '.pld'], work)
        jed = work / (base + '.jed')
        pins, fields, _ = pld_pins(pld)
        pins.update(doc_pins(read_text(work / (base + '.doc'))))
        try:
            order, _ = order_columns(split_si(si_text)[1], pins, fields)
        except Unsupported as e:
            print('SKIP %s: %s' % (base, e))
            continue
        csim = runner.run('csim', ['-lf', '-u', runner.library, base], work, code=None)
        so = read_text(work / (base + '.so'))
        listing = vector_lines(so)
        assert listing, (base, csim.stdout)
        # csim reports an output that does not settle; jedsim shows it
        # as ~X. Those levels are not compared.
        unstable = []
        for line in so.split('\n'):
            if re.match(r'^\d{4}: ', line):
                unstable.append(set())
            m = re.match(r'^\[\d+sa\] unstable output:\s+(\S+)', line)
            if m and unstable:
                unstable[-1].add(pins[m.group(1)][0])
        csim_mismatches = csim.stdout.count('user expected')

        columns = columns_of(runner, jed)
        position = {pin: i for i, (pin, _) in enumerate(columns)}
        # ORDER column -> (pin, inverted); an active low name holds the
        # complement of the pin level.
        mapping = []
        for name, negated in order:
            pin, low = pins[name]
            mapping.append((pin, low != negated))

        def to_levels(chars):
            assert len(chars) == len(mapping), (base, chars, mapping)
            values = ['X' if not out else '*' for _, out in columns]
            for c, (pin, inverted) in zip(chars, mapping):
                if pin not in position:
                    continue    # an input the fuse map does not use
                values[position[pin]] = SWAP.get(c, c) if inverted else c
            return ''.join(values)

        def settled(values, pins):
            """No expectation for an output csim found unstable."""
            return ''.join('*' if pin in pins and c in 'HL' else c
                           for c, (pin, _) in zip(values, columns))

        # The vectors of the .si file as v lines; the listing has the levels
        # csim computed.
        vectors = []
        reading = False
        for raw in si_text.split('\n'):
            code = re.sub(r'/\*.*?\*/', '', raw).strip()
            if re.match(r'vectors\s*:', code, re.I):
                reading = True
            elif reading and code and not code.startswith('$'):
                vectors.append(settled(to_levels(code.replace(' ', '').upper()),
                                       unstable[len(vectors)]))
        results = [to_levels(line[6:].replace(' ', '')) for line in listing]
        assert len(vectors) == len(results), (base, len(vectors), len(results))
        out = runner.jedsim(jed, ''.join('v %s\n' % v for v in vectors), code=None)
        lines = [line for line in out.stdout.split('\n') if line.startswith('#')]
        assert len(lines) == len(results), (base, len(lines), len(results), out.stderr)
        out_pins = [pin for pin, o in columns if o]
        for line, want, skip in zip(lines, results, unstable):
            got = outputs(line)
            for name, pin in zip(got, out_pins):
                level = want[position[pin]]
                if pin in skip or level not in 'HLZX':
                    continue
                assert level == got[name], (base, line, want)
        mismatches = out.stdout.count('user expected')
        assert mismatches == csim_mismatches, (base, mismatches, csim_mismatches, out.stdout[-2000:])
        assert out.returncode == (1 if mismatches else 0), (base, out.returncode)
        if not mismatches:
            # A wrong expectation is reported and sets exit status 1.
            k, i = next((k, i) for k in reversed(range(len(vectors)))
                        for i, (_, o) in enumerate(columns) if o and vectors[k][i] in 'HL')
            wrong = vectors[k][:i] + SWAP[vectors[k][i]] + vectors[k][i + 1:]
            out = runner.jedsim(jed, ''.join('v %s\n' % v for v in vectors[:k] + [wrong]), code=1)
            assert out.stdout.count('user expected') == 1, out.stdout
            assert '1 expected level differed' in out.stdout, out.stdout
        designs += 1
    assert designs >= 10, designs
    return designs


def compile_design(runner, root, name, device, body, options='-jxm1'):
    work = root / name
    work.mkdir()
    (work / (name + '.pld')).write_text('Name %s;\nDevice %s;\n%s' % (name, device, body))
    runner.run('cupl', [options, '-u', runner.library, name + '.pld'], work)
    return work / (name + '.jed')


def stepper_cases(runner, root):
    # A registered g22v10 design: preload after settling, then clock.
    jed = compile_design(runner, root, 'reg22', 'g22v10',
                         'Pin 1 = clk; Pin 2 = a; Pin 3 = b; Pin 23 = q; Pin 22 = !r;\n'
                         'Pin 21 = y;\n'
                         'q.d = a; r.d = q & b; y = q & b # !a;\n'
                         'q.ar = \'b\'0; q.sp = \'b\'0;\n')
    out = runner.jedsim(jed, 'state\nstep\npreload R23=1\nstate\nset b=1\nstep\nclock\nstate\n').stdout
    lines = out.split('\n')
    assert lines[0] == 'state: R23=0 R22=0', out
    steps = [line for line in lines if line.startswith('#')]
    assert outputs(steps[0])['q'] == 'L', out
    assert outputs(steps[1])['q'] == 'H', out           # preload, no clock
    assert outputs(steps[2])['y'] == 'H', out           # q & b
    assert steps[3].startswith('#5 '), out              # clock: two transitions
    assert outputs(steps[3])['q'] == 'L' and outputs(steps[3])['r'] == 'L', out
    assert lines[3] == 'state: R23=1 R22=0' and lines[-2] == 'state: R23=0 R22=1', out
    # The default clock pin, and an explicit one.
    out = runner.jedsim(jed, 'set a=1\nclock clk\n').stdout
    assert outputs(out.split('\n')[0])['q'] == 'H', out

    # X propagation: an unknown input reaches dependent outputs only.
    out = runner.jedsim(jed, 'set a=X b=0\nstep\nclock\n').stdout
    first, second = [outputs(line) for line in out.split('\n') if line.startswith('#')]
    assert first['y'] == 'X' and first['q'] == 'L', out
    assert second['q'] == 'X' and second['r'] == 'H', out   # !r = q & b = 0
    out = runner.jedsim(jed, 'preload R23=X\nstate\n').stdout
    assert 'R23=X' in out and outputs(out.split('\n')[0])['q'] == 'X', out

    # -e, comments and blank commands, names by number and P<n>.
    out = runner.run('jedsim', ['-u', runner.library, '-e', 'set 2=1 P3=1; step # comment',
                                '-e', ';eval', jed], jed.parent).stdout
    steps = [outputs(line) for line in out.split('\n') if line.startswith('#')]
    assert len(steps) == 2 and steps[0]['y'] == 'L', out
    # Without names the pins are P<n>.
    out = runner.jedsim(jed, 'step\n', '--no-names').stdout
    assert 'P23=L' in out and 'P2=0' in out, out

    # Errors: exit status 2 and the rest of a script is not run.
    for script, message in [('set nosuch=1\nstep\n', "unknown pin 'nosuch'"),
                            ('set a=H\n', 'takes 0, 1, X or Z'),
                            ('set P99=1\n', "unknown pin 'P99'"),
                            ('frobnicate\n', 'unknown command'),
                            ('v 01\n', 'values for'),
                            ('preload Q1=1\n', "unknown storage 'Q1'"),
                            ('preload R23=2\n', 'expected STORAGE'),
                            ('clock a b\n', 'at most one pin')]:
        result = runner.jedsim(jed, script, code=2)
        assert message in result.stderr, (script, result.stderr)
        assert '#' not in result.stdout, (script, result.stdout)
    # quit stops reading.
    out = runner.jedsim(jed, 'quit\nset nosuch=1\n').stdout
    assert out == '', out
    # Usage errors and missing files.
    runner.run('jedsim', ['-u', runner.library], root, code=2)
    result = runner.run('jedsim', ['-u', runner.library, root / 'missing.jed'], root, code=2,
                        stdin='')
    assert 'jedsim:' in result.stderr, result.stderr

    # Driving an output pin: a bidirectional pin read back by the array.
    jed = compile_design(runner, root, 'bidir', 'g16v8',
                         'Pin 2 = a; Pin 3 = en; Pin 14 = io; Pin 15 = w;\n'
                         'io = a; io.oe = en; w = io;\n')
    out = runner.jedsim(jed, 'step\nset io=1\nstep\nset io=0\nstep\nset en=1 a=1 io=0\nstep\n'
                        'set io=Z\nstep\n').stdout
    steps = [outputs(line) for line in out.split('\n') if line.startswith('#')]
    assert steps[0]['io'] == 'Z' and steps[0]['w'] == 'X', out
    assert steps[1]['w'] == 'H' and steps[2]['w'] == 'L', out
    assert steps[3]['io'] == 'X(conflict)', out
    assert steps[4]['io'] == 'H' and steps[4]['w'] == 'H', out
    # A v line drives an output column with 0/1.
    cols = columns_of(runner, jed)
    assert cols == [(2, False), (3, False), (14, True), (15, True)], cols
    out = runner.jedsim(jed, 'v 001H\n').stdout
    assert outputs(out.split('\n')[0])['w'] == 'H', out

    # An unstable latch: combinational feedback that oscillates.
    jed = compile_design(runner, root, 'ring', 'g16v8',
                         'Pin 2 = en; Pin 17 = r;\nr = !r & en;\n')
    out = runner.jedsim(jed, 'step\nset en=1\nstep\n').stdout
    steps = [outputs(line) for line in out.split('\n') if line.startswith('#')]
    assert steps[0]['r'] == 'L', out
    assert steps[1]['r'] == '~X', out
    out = runner.jedsim(jed, 'v 1X\nv 1H\n', code=1).stdout
    assert out.count('user expected') == 1, out

    # Devices without a decoder fail at load with the decoder's message.
    bad = root / 'bad.jed'
    bad.write_text('\x02\nQF7*\nL0 0101010*\n\x030000\n')
    result = runner.run('jedsim', ['-u', runner.library, bad], root, code=2, stdin='')
    assert 'jedsim: ' in result.stderr and 'bad.jed' in result.stderr, result.stderr


def atf_case(runner, root):
    """An ATF1502 map from cupl and the built-in fitter."""
    empty = root / 'nofitters'
    empty.mkdir()
    env = dict(runner.env, FUSECRAFT_FIT150X_MODE='extended', FITTERDIR=str(empty))
    saved = runner.env
    runner.env = env
    try:
        jed = compile_design(runner, root, 'atf', 'f1502plcc44',
                             'Pin 43 = clk; Pin 4 = a; Pin 5 = b; Pin 8 = q; Pin 9 = y;\n'
                             'q.d = a; q.ck = clk; y = q & b;\n')
    finally:
        runner.env = saved
    out = runner.jedsim(jed, 'help\nstate\nstep\nset a=1 b=1\nstep\nclock\nset a=0\nclock clk\n').stdout
    assert re.search(r'^columns: a b q\(out\) y\(out\) clk$', out, re.M), out
    assert re.search(r'^state: MC\d+=0$', out, re.M), out
    steps = [outputs(line) for line in out.split('\n') if line.startswith('#')]
    assert steps[1]['q'] == 'L' and steps[2]['q'] == 'H' and steps[2]['y'] == 'H', out
    assert steps[3]['q'] == 'L', out
    storage = re.search(r'^state: (MC\d+)=0$', out, re.M).group(1)
    out = runner.jedsim(jed, 'step\npreload %s=1\n' % storage).stdout
    steps = [outputs(line) for line in out.split('\n') if line.startswith('#')]
    assert steps[1]['q'] == 'H', out


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    if not library.is_file():
        print('SKIP: device library is required')
        return 77
    runner = Runner(bindir, library)
    with tempfile.TemporaryDirectory(prefix='jedsim-') as temp:
        root = Path(temp)
        designs = vector_cases(runner, root)
        stepper_cases(runner, root)
        atf_case(runner, root)
    print('jedsim: %d designs against csim -f, %d checks passed' % (designs, runner.checks))
    return 0


if __name__ == '__main__':
    sys.exit(main())
