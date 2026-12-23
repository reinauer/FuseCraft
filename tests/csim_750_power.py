#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""ATF750C EXT pin-controlled power-down in JEDEC simulation.

The ATF750C data sheet does not describe the EXT option. The model is an
assumption carried over from the ATF16V8C/20V8C/22V10C power-down types
(ATF16V8C data sheet 0425I, section 3.7), which WinCUPL lists with the same
pin and wording: a high control holds outputs, output enables and register
state, and inputs, clocks and asynchronous resets are ignored until it is
low again. Not yet confirmed on ATF750C hardware.
"""
import itertools
import os
import re
from pathlib import Path
import subprocess
import sys
import tempfile

from defects import fuses

# DIP numbers; PLCC28 adds one pin per side.
LCC = [2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14, 16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]

# (clock, a, b, pd, rst, en). The clock is '0', '1' or a 'C' pulse.
SAMPLES = [
    ('0', 0, 0, 0, 0, 1), ('C', 1, 0, 0, 0, 1),
    # Asleep: data, clock pulses, OE and reset changes are ignored.
    ('0', 0, 1, 1, 0, 1), ('C', 0, 1, 1, 0, 0), ('0', 0, 0, 1, 1, 1),
    ('0', 0, 1, 0, 0, 1), ('C', 0, 0, 0, 0, 1), ('0', 1, 0, 0, 0, 0),
    # A disabled output stays high impedance while asleep. A clock that
    # rises while asleep produces an edge on waking.
    ('0', 1, 0, 1, 0, 1), ('1', 1, 0, 1, 0, 1), ('1', 1, 0, 0, 0, 1),
    ('0', 0, 0, 0, 1, 1), ('C', 1, 1, 0, 0, 1), ('C', 0, 1, 1, 0, 1),
    ('0', 0, 0, 0, 0, 1),
]


def expected(samples, held='X'):
    """Oracle: q.d = a with reset rst on the global clock; y = a & !b, y.oe = en."""
    q, previous, rows = 0, 0, []
    outputs = (held, held)
    for ck, a, b, pd, rst, en in samples:
        if not pd:
            if rst:
                q = 0
            elif ck == 'C' or (ck == '1' and previous == 0):
                q = a
            previous = int(ck == '1')
            outputs = ('LH'[q], 'LH'[a & (1 - b)] if en else 'Z')
        rows.append(f'{ck}{a}{b}{pd}{rst}{en}' + ''.join(outputs))
    return rows


def main():
    bindir = Path(sys.argv[1]).resolve()
    env = dict(os.environ, FUSECRAFT_SHARE=str(bindir.parent / 'share/fusecraft'))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    checks = 0
    with tempfile.TemporaryDirectory(prefix='csim-750-power-') as tmp:
        root = Path(tmp)

        def run(tool, args, work, code=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == code, (work.name, tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def vector_rows(text):
            return [line[6:].replace(' ', '') for line in text.splitlines()
                    if re.match(r'\d{4}: ', line)]

        for lcc, keeper in itertools.product((False, True), repeat=2):
            name = 'v750cext' + ('ppk' if keeper else '') + ('lcc' if lcc else '')
            work = root / name
            work.mkdir()

            def p(n):
                return LCC[n - 1] if lcc else n
            clk, a, b, pd, rst, en, y, q = (p(n) for n in (1, 2, 3, 4, 5, 6, 22, 23))
            (work / 'test.pld').write_text(
                f'Name test; Device {name}; pin {clk}=clk; pin {a}=a; pin {b}=b; '
                f'pin {rst}=rst; pin {en}=en; pin {y}=y; pin {q}=q; '
                'q.d=a; q.ckmux=clk; q.ar=rst; y=a&!b; y.oe=en;')
            run('cupl', ['-jaxm1', 'test.pld'], work)
            # Smaller maps for sequential comparison, the second with an
            # inverted register input.
            for design, data in (('s', 'a'), ('d', '!a')):
                (work / f'{design}.pld').write_text(
                    f'Name {design}; Device {name}; pin {clk}=clk; pin {a}=a; pin {y}=y; '
                    f'pin {q}=q; q.d={data}; q.ckmux=clk; y=a;')
                run('cupl', ['-jaxm1', f'{design}.pld'], work)
            bits = fuses(work / 'test.jed')
            assert bits[14499:14501] == [1, int(keeper)], name
            # The JEDEC path must work without source or equation metadata.
            (work / 'test.pld').unlink()
            (work / 'test.abs').unlink()

            def vectors(order, rows):
                (work / 'test.si').write_text('ORDER:' + ','.join(order) + ';\nVECTORS:\n' +
                                             '\n'.join(rows) + '\n')

            order = [f'P{n}' for n in (clk, a, b, pd, rst, en, q, y)]
            rows = expected(SAMPLES)
            vectors(order, rows)
            run('csim', ['-fl', 'test'], work)
            assert vector_rows((work / 'test.so').read_text()) == rows, name
            # Each held value is checked: a wrong level must be reported.
            for i in (2, 3, 4, 8, 9):
                wrong = rows.copy()
                level = wrong[i][-2]
                wrong[i] = wrong[i][:-2] + ('L' if level == 'H' else 'H') + wrong[i][-1]
                vectors(order, wrong)
                assert 'user expected' in run('csim', ['-fl', 'test'], work, 1), (name, i)
            # The control polarity follows the physical pin alias.
            inverted = [r[:3] + str(1 - int(r[3])) + r[4:] for r in rows]
            vectors([f'!P{pd}' if s == f'P{pd}' else s for s in order], inverted)
            run('csim', ['-fl', 'test'], work)
            # Omitting the dedicated control means active operation.
            awake = [s for s in SAMPLES if not s[3]]
            vectors([s for s in order if s != f'P{pd}'],
                    [r[:3] + r[4:] for r in expected(awake)])
            run('csim', ['-fl', 'test'], work)
            # High in the first vector has no sampled output to hold, and a
            # clock pulse while asleep is ignored on waking.
            first = expected([('0', 1, 0, 1, 0, 1), ('C', 1, 0, 1, 0, 1), ('0', 1, 0, 0, 0, 1)])
            assert first == ['010101XX', 'C10101XX', '010001LH'], first
            vectors(order, first)
            run('csim', ['-fl', 'test'], work)
            # X or Z on the control is never taken as a known level: the held
            # state becomes unknown. An awake vector recovers the
            # combinational output and a clock loads a new register value.
            for level in 'XZ':
                vectors(order, rows[:2] + [f'000{level}01XX', '000001XL', 'C10001HH'])
                run('csim', ['-fl', 'test'], work)
                for known in ('HH', 'HL', 'LL'):
                    vectors(order, rows[:2] + [f'000{level}01{known}'])
                    assert 'user expected' in run('csim', ['-fl', 'test'], work, 1), (name, level)
            # An active product cannot use the reserved control as logic.
            bad = list(bits)
            row = next(r for r in range(171) if 0 in bits[r * 84:r * 84 + 84] and
                       1 in bits[r * 84:r * 84 + 84])
            bad[row * 84 + 59] = 0
            (work / 'bad.jed').write_text('\x02\n*QF%d*QP%d*F0*L0 %s*\n\x03' %
                                          (len(bad), 28 if lcc else 24, ''.join(map(str, bad))))
            (work / 'bad.si').write_text((work / 'test.si').read_text())
            assert 'power-down pin is also used' in run('csim', ['-fl', 'bad'], work, 1)

            # Power-down adds storage even to combinational logic.
            out = run('jedcompare', ['test.jed', 'test.jed'], work, 2)
            assert 'stateful design' in out and '--sequential' in out, out
            # Sequential comparison includes the control as an input.
            out = run('jedcompare', ['--sequential', 's.jed', 's.jed'], work)
            assert 'Equivalent:' in out and '3 used inputs' in out, out
            out = run('jedcompare', ['--sequential', 's.jed', 'd.jed'], work, 1)
            assert 'Not equivalent:' in out, out
            # The sequential API retains held state per model.
            run('v8_power_seq_test', ['test.jed', library, a, pd, en, clk, q, 0, 1], work)
            run('v8_power_seq_test', ['test.jed', library, a, pd, en, 0, y, 0, 1], work)

        # Without EXT, the same physical pad remains an ordinary input.
        for lcc in (False, True):
            work = root / ('normal-lcc' if lcc else 'normal-dip')
            work.mkdir()
            name, data, output = ('v750clcc', 5, 27) if lcc else ('v750c', 4, 23)
            (work / 'test.pld').write_text(
                f'Name test; Device {name}; pin {data}=a; pin {output}=q; q=a;')
            run('cupl', ['-jaxm1', 'test.pld'], work)
            assert fuses(work / 'test.jed')[14499] == 0
            (work / 'test.pld').unlink()
            (work / 'test.abs').unlink()
            (work / 'test.si').write_text(f'ORDER:P{data},P{output};\nVECTORS:\n0L\n1H\n0L\n')
            run('csim', ['-fl', 'test'], work)
            run('jedcompare', ['--sequential', 'test.jed', 'test.jed'], work)
    print(f'PASS: {checks} ATF750C EXT power-down checks across DIP, PLCC and keeper variants')


if __name__ == '__main__':
    main()
