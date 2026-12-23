#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Shared reset and preset terms act on every register in both simulations.

A GAL22V10 has one asynchronous reset and one synchronous preset term for
all ten registers, a PAL32VX10 one synchronous reset and one asynchronous
preset term, an ATF750C one synchronous preset term.  The design may give
such a term an equation through any one register; the fuse map then has it
once and it acts on all of them.  csim applies it to every register of a
compiled design as well (WinCUPL's csim left the registers without their
own equation alone), so the compiled design and its fuse map simulate
alike.  The PLS155 has one reset and one preset term per bank of two
registers: there the term must not reach the other bank.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HEADER = ('Name t; Partno x; Date x; Revision 1; Designer x; Company x; '
          'Assembly x; Location x;\n')
# clk, a, r, s
VECTORS = ['0000', 'C100', '0110', 'C100', 'C000', 'C001', 'C101', '0010',
           'C110', 'C011', '0100', 'C100', '0001', 'C001']
# device: pins of clk, a, r, s; register pins; asynchronous/synchronous
# kind of each control extension; extra equations; power-up level
DEVICES = {
    'g22v10': ((1, 2, 3, 4), (23, 22, 21, 14), {'ar': 'async', 'sp': 'sync'}, '', 0),
    'p22v10': ((1, 2, 3, 4), (23, 22, 21, 14), {'ar': 'async', 'sp': 'sync'}, '', 0),
    'g18v10': ((1, 2, 3, 4), (19, 18, 17, 9), {'ar': 'async', 'sp': 'sync'}, '', 0),
    'p32vx10': ((1, 2, 3, 4), (23, 22, 21, 14), {'sr': 'sync', 'ap': 'async'}, '', 1),
    'v750c': ((1, 2, 3, 4), (23, 22, 21, 14), {'sp': 'sync'}, '{q}.ck = clk;', 0),
}
RESETS = ('ar', 'sr')


def expected(controls, drivers, start):
    """Pin levels of the registers q0..q3 (data a, !a, a, !a) when the
    control extensions in `drivers` (extension -> input column) act on all
    of them.  Registers start at `start`; reset loads 0, preset 1."""
    state = [start] * 4
    rows = []
    for vector in VECTORS:
        clock, inputs = vector[0] == 'C', {'a': int(vector[1]), 'r': int(vector[2]), 's': int(vector[3])}
        forced = None
        for ext, column in drivers.items():
            if controls[ext] == 'async' and inputs[column]:
                forced = 0 if ext in RESETS else 1
        if forced is not None:
            state = [forced] * 4
        elif clock:
            sync = [0 if ext in RESETS else 1 for ext, column in drivers.items()
                    if controls[ext] == 'sync' and inputs[column]]
            if sync:
                state = [sync[0]] * 4
            else:
                state = [inputs['a'] ^ (i & 1) for i in range(4)]
        rows.append(vector + ''.join('LH'[q] for q in state))
    return rows


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='csim-shared-controls-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected_rc=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            assert p.returncode == expected_rc, (work.name, tool, args, p.stdout, p.stderr)
            checks += 1
            return p.stdout + p.stderr

        def listing(work):
            text = (work / 't.so').read_text(errors='replace').replace('\r', '')
            return re.findall(r'^\d{4}: \S+', text, re.M)

        def simulate(work, device, pins, regs, body, rows):
            src = HEADER + f'Device {device};\n'
            src += ' '.join(f'pin {p} = {n};' for p, n in zip(pins, ('clk', 'a', 'r', 's'))) + '\n'
            src += ' '.join(f'pin {p} = q{i};' for i, p in enumerate(regs)) + '\n'
            src += ' '.join(f'q{i}.d = {"!" if i & 1 else ""}a;' for i in range(len(regs))) + '\n'
            src += body + '\n'
            work.mkdir()
            (work / 't.pld').write_text(src)
            run('cupl', ['-jax', 't.pld'], work)
            si = (HEADER + f'Device {device};\nORDER: clk, a, r, s, ' +
                  ', '.join(f'q{i}' for i in range(len(regs))) + ';\nVECTORS:\n' +
                  '\n'.join(rows) + '\n')
            (work / 't.si').write_text(si)
            run('csim', ['-l', 't'], work)
            compiled = listing(work)
            run('csim', ['-fl', 't'], work)
            assert listing(work) == compiled, (work.name, compiled, listing(work))
            # The expected values are compared: a wrong one fails.
            wrong = rows[2][:-1] + ('H' if rows[2][-1] == 'L' else 'L')
            (work / 't.si').write_text(si.replace('\n' + rows[2] + '\n', '\n' + wrong + '\n', 1))
            assert 'user expected' in run('csim', ['-l', 't'], work, 1), work.name
            return compiled

        for device, (pins, regs, controls, extra, start) in DEVICES.items():
            extra_eqs = ' '.join(extra.format(q=f'q{i}') for i in range(len(regs))) if extra else ''
            for ext in controls:
                column = 'r' if ext in RESETS else 's'
                rows = expected(controls, {ext: column}, start)
                # The equation given through the first, a middle or the
                # last register acts on all four.
                for owner in range(len(regs)):
                    body = extra_eqs + f' q{owner}.{ext} = {column};'
                    simulate(root / f'{device}-{ext}-{owner}', device, pins, regs, body,
                             rows)
                # The same equation on every register is the same term.
                body = extra_eqs + ' ' + ' '.join(f'q{i}.{ext} = {column};' for i in range(len(regs)))
                simulate(root / f'{device}-{ext}-all', device, pins, regs, body, rows)
            if len(controls) == 2:
                rows = expected(controls, {ext: 'r' if ext in RESETS else 's' for ext in controls}, start)
                exts = list(controls)
                body = extra_eqs + f' q1.{exts[0]} = {"r" if exts[0] in RESETS else "s"};'
                body += f' q3.{exts[1]} = {"r" if exts[1] in RESETS else "s"};'
                simulate(root / f'{device}-both', device, pins, regs, body, rows)

        # PLS155: registers 17/16 and 15/14 are two banks with their own
        # reset and preset terms.  The pads show inverted Q, so a reset
        # register reads high and a preset one low.
        work = root / 'f155'
        work.mkdir()
        (work / 't.pld').write_text(
            HEADER + 'Device f155;\npin 1 = clk; pin 2 = a; pin 3 = r; pin 4 = s;\n'
            'pin 17 = q0; pin 16 = q1; pin 15 = q2; pin 14 = q3;\n'
            'q0.d = a; q1.d = a; q2.d = a; q3.d = a;\nq0.ar = r; q3.ap = s;\n')
        run('cupl', ['-jax', 't.pld'], work)
        rows = ['0000HHHH', 'C100HHHH', '0001HHLL', 'C101HHLL', 'C100HHHH',
                'C000LLLL', '0010HHLL', 'C010HHLL', 'C000LLLL', '0011HHLL']
        (work / 't.si').write_text(HEADER + 'Device f155;\nORDER: clk, a, r, s, q0, q1, q2, q3;\n'
                                   'VECTORS:\n' + '\n'.join(rows) + '\n')
        run('csim', ['-l', 't'], work)
    print(f'PASS: {checks} runs; shared reset and preset terms act on every register')


if __name__ == '__main__':
    main()
