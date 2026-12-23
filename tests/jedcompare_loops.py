#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, FuseCraft team
"""Check jedcompare on combinational loops: latches built from logic
feedback hold their level, matched latches prove equal, a latch that
behaves differently gives a real counterexample, a loop without a
settled level is reported as an oscillation, and a difference that
depends on the order in which two cells of a loop switch is reported as
a race, not as a difference. Two fits of one latch that each map cuts at
another cell still prove equal, cut again at the cells of the same
names."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HEAD = ('Name test; Device epm7032splcc44;\n'
        'Pin 4 = d; Pin 5 = g; Pin 6 = r; Pin 8 = y; Pin 9 = z;\n')
# A latch open while g is high, in a buried cell ...
LATCH = HEAD + 'Pinnode = q;\nq = d & g # q & !g;\ny = q;\nz = !q & r;\n'
# ... the same latch held through the feedback of its output pin, with
# its complement in the buried cell ...
PIN = HEAD + 'Pinnode = n;\nn = !(d & g # !n & !g);\ny = !n;\nz = n & r;\n'
# ... and logic that only differs while g is low: no hold.
OPEN = HEAD + 'Pinnode = q;\nq = d & g;\ny = q;\nz = !q & r;\n'
# A loop that inverts itself while en is high: a ring oscillator.
RING = ('Name ring; Device epm7032splcc44;\n'
        'Pin 4 = en; Pin 5 = b; Pin 8 = y; Pin 9 = z;\n'
        'Pinnode = q;\nq = !(q & en);\ny = q;\nz = b;\n')
# A set-reset latch of two NOR cells. Set and reset both high hold both
# cells low; released together, the cell that switches first wins: a
# race. Held at one cut net, the loop would settle as if the other cell
# followed at once.
NOR = ('Name nor; Device epm7032splcc44;\n'
       'Pin 4 = s; Pin 5 = r; Pin 8 = y; Pin 9 = z;\n'
       'Pinnode = qa; Pinnode = qb;\nqa = !(s # qb);\nqb = !(r # qa);\ny = qa;\nz = qb;\n')
# The same latch in one cell that holds the reset side: equal wherever
# the NOR latch does not race.
ONE = ('Name one; Device epm7032splcc44;\n'
       'Pin 4 = s; Pin 5 = r; Pin 8 = y; Pin 9 = z;\n'
       'Pinnode = qb;\nqb = !r & s # !r & qb;\ny = !s & !qb;\nz = qb;\n')

# A latch of two cells, qa (LC2) and qb (LC1), with e = x # w on a pin.
# Where qb reads qa in two terms, the map is cut at qa, the net the loop
# reads most; where qb reads it once, through e, at the lower cell, qb.
CUT = ('Name cut; Device epm7032splcc44;\n'
       'Pin 4 = d; Pin 5 = g; Pin 6 = x; Pin 8 = w; Pin 9 = y; Pin 11 = z; Pin 12 = e;\n'
       'Pinnode 45 = qb; Pinnode 46 = qa;\n'
       'qa = d & g # qb & !g;\ny = qa; z = qb; e = x # w;\n')
CUT_TERMS = CUT + 'qb = qa & x # qa & w;\n'
CUT_PIN = CUT + 'qb = qa & e;\n'
# ... and one that lets go of the level while d is low.
CUT_OTHER = CUT + 'qb = qa & e & d;\n'


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    if not library.is_file():
        print('SKIP: device library is required')
        return 77
    checks = 0
    with tempfile.TemporaryDirectory(prefix='jedcompare loops ') as temp:
        root = Path(temp)
        empty = root / 'empty'
        empty.mkdir()
        env = dict(os.environ, LIBCUPL=str(library), FUSECRAFT_SHARE=str(library.parent),
                   FITTERDIR=str(empty))
        env.pop('FUSECRAFT_FITTERS', None)

        def run(tool, args, cwd=root, code=0):
            nonlocal checks
            result = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)], cwd=cwd,
                                    env=env, capture_output=True, text=True, timeout=300)
            text = result.stdout + result.stderr
            assert code is None or result.returncode == code, (tool, args, result.returncode,
                                                               text)
            checks += 1
            return text

        def fit(name, source):
            work = root / name
            work.mkdir()
            (work / 'test.pld').write_text(source)
            run('cupl', ['-jxm1', '-u', library, 'test.pld'], work)
            return work / 'test.pof'

        def compare(*args, code=0):
            return run('jedcompare', ['-u', library, *args], code=code)

        def loops(path):
            text = compare('--list-state', path)
            return re.findall(r'^(L\d+)=X$', text, re.M)

        latch, pin, open_, ring = (fit('latch', LATCH), fit('pin', PIN), fit('open', OPEN),
                                   fit('ring', RING))
        nor, one = fit('nor', NOR), fit('one', ONE)
        # The held level of each loop is storage, unknown at power-up.
        (a,), (b,) = loops(latch), loops(pin)
        assert not loops(open_)

        # Equal latches. Matched like registers, for every power-up level
        # the two share, whichever polarity each holds.
        out = compare('--registers', latch, pin)
        assert re.search(r'Equivalent from power-up: 2 outputs, .*held loop levels 1 and 1',
                         out), out
        out = compare('--registers', latch, latch)
        assert 'held loop levels 1 and 1' in out, out
        # Stepped, the latches hold their level; the level they power up
        # at is unknown, so an output that reads it before it is written
        # is not comparable, and a shared seed decides.
        out = compare('--sequential', latch, pin, code=2)
        assert 'reads a combinational loop whose power-up level is unknown' in out, out
        assert 'Shortest input trace: 1 steps' in out, out
        # The cut of the pin map holds the latch level or its complement:
        # one seed pairing proves the maps, the other is a real
        # difference.
        verdicts = {}
        for seed in ('s', '!s'):
            text = run('jedcompare', ['-u', library, '--sequential', '--preload-left', f'{a}=s',
                                      '--preload-right', f'{b}={seed}', latch, pin],
                       code=None)
            verdicts[seed] = 'Equivalent' if re.search(r'^Equivalent: ', text, re.M) else \
                'Not equivalent' if 'Not equivalent: P' in text else text
        assert sorted(verdicts.values()) == ['Equivalent', 'Not equivalent'], verdicts

        # A difference in the latch behaviour only: written high, then
        # closed, the latch holds 1 where the other map gives 0. The
        # trace does not depend on the power-up level.
        out = compare('--sequential', latch, open_, code=1)
        assert 'Not equivalent: P8 is 1 versus 0' in out, out
        steps = re.findall(r'^Step \d+: (.*)$', out, re.M)
        assert len(steps) == 2 and 'P5=1' in steps[0] and 'P5=0' in steps[1], out
        assert 'P4=1' in steps[0], out
        out = compare('--registers', latch, open_, code=2)
        assert 'P8 is not proven' in out, out

        # A ring oscillator: no settled level while en is high.
        out = compare('--sequential', ring, ring, code=2)
        assert 'the combinational loop through' in out and 'oscillates' in out, out
        steps = re.findall(r'^Step \d+: (.*)$', out, re.M)
        assert steps and 'P4=1' in steps[-1], out
        out = compare('--registers', ring, ring, code=2)
        assert 'can oscillate at the first step' in out, out
        assert 'Does not settle from power-up with inputs: P4=1' in out, out
        # Not reading the oscillating pin, the maps compare.
        out = compare('--sequential', '-i', '8', ring, ring)
        assert re.search(r'^Equivalent:', out, re.M), out

        # Set and reset released together: the NOR latch races, so the
        # level that the held model gives is no counterexample.
        out = compare('--sequential', nor, one, code=2)
        assert 'Not equivalent' not in out, out
        assert 'race: P8 is 0 versus 1' in out, out
        assert 'has no single settled level (a race)' in out, out
        steps = re.findall(r'^Step \d+: (.*)$', out, re.M)
        assert steps == ['P4=1 P5=1', 'P4=0 P5=0'], out
        # Random sequences meet the race too, and do not report it as a
        # difference either.
        out = compare('--sequential', '--sample', '200', nor, one, code=None)
        assert 'Not equivalent' not in out, out

        # The two maps cut the latch at different cells, whose held
        # levels do not pair; cut again at the cell of the left map's
        # cut, the right one proves equal, either way round.
        terms, pin_e, other = fit('terms', CUT_TERMS), fit('pin e', CUT_PIN), fit('other', CUT_OTHER)
        for left, right in ((terms, pin_e), (pin_e, terms)):
            out = compare('--registers', left, right)
            assert re.search(r'Equivalent from power-up: 3 outputs, .*held loop levels 1 and 1',
                             out), out
        # A latch that behaves differently is not proven.
        out = compare('--registers', terms, other, code=2)
        assert 'P9 is not proven: the registers it reads do not match' in out, out

        # Maps without loops keep their storage and verdicts.
        assert '(no storage)' in compare('--list-state', open_)
        assert re.search(r'^Equivalent:', compare('--sequential', open_, open_), re.M)

    print(f'PASS: {checks} combinational loop checks')
    return 0


if __name__ == '__main__':
    sys.exit(main())
