#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL26V12 registers without .ckmux clock from pin 4 in both simulations.

Each PAL26V12 macrocell selects CLK1/I0 (pin 1) or CLK2/I3 (pin 4) with
its S2 bit, 1 (erased) for pin 1 and 0 (programmed) for pin 4 (AMD
PALCE26V12, publication 16072).  cupl writes the 1 only for a .ckmux
that names pin 1; without .ckmux the bit stays 0 and the fuse map clocks
the register from pin 4, as WinCUPL's map does.  WinCUPL's csim clocked
such a register from pin 1, the library's first clock connection, so the
compiled design and its fuse map disagreed: with pin 4 held, the fuse
map's registers stayed at their power-up low.  csim now binds the clock
the fuse map selects, and cupl notes each register without .ckmux
([0029cb]).

Every cell is checked with clk on pin 1 and a data input on pin 4, with
an unused pin 4, with .ckmux = pin 1 and with .ckmux = pin 4.  The same
vectors run through csim and csim -f, which must agree with each other
and with the expected values.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HEADER = ('Name t; Partno x; Date x; Revision 1; Designer x; Company x; '
          'Assembly x; Location x;\n')
OUTPUTS = (27, 26, 25, 24, 23, 22, 20, 19, 18, 17, 16, 15)


def expected(vectors, clock):
    """Pin levels of q (q.d = a) for vectors of (pin 1, pin 4, a) when the
    register clocks on the rising edge of `clock` (1 or 4, 0 never)."""
    state, previous, rows = 0, {1: 0, 4: 0}, []
    for ck1, ck4, a in vectors:
        level = {1: ck1, 4: ck4}
        if clock and not previous[clock] and level[clock]:
            state = a
        previous = level
        rows.append(state)
    return rows


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='csim-pal26-clock-') as temp:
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

        # (pin 1, pin 4, a): edges on pin 1 alone, then on pin 4 alone.
        events = [(0, 0, 0), (1, 0, 1), (0, 0, 1), (1, 0, 1), (0, 0, 0),
                  (0, 1, 1), (0, 0, 0), (0, 1, 0), (1, 1, 1), (0, 0, 1),
                  (0, 1, 1), (1, 0, 0), (0, 0, 0), (0, 1, 0)]
        for pin in OUTPUTS:
            for case in ('default', 'unused4', 'ckmux1', 'ckmux4'):
                work = root / f'{pin}-{case}'
                work.mkdir()
                names = {1: 'clk', 4: 'c'}
                if case == 'ckmux4':
                    names = {1: 'c', 4: 'clk'}
                body = f'pin 1 = {names[1]}; pin 2 = a; pin {pin} = q;\n'
                if case != 'unused4':
                    body += f'pin 4 = {names[4]};\n'
                body += 'q.d = a;\n'
                if case.startswith('ckmux'):
                    body += 'q.ckmux = clk;\n'
                (work / 't.pld').write_text(HEADER + 'Device p26v12;\n' + body)
                out = run('cupl', ['-ja', 't.pld'], work)
                note = '[0029cb] Please note: no .ckmux, register clocks from pin 4:  q'
                if case.startswith('ckmux'):
                    assert '[0029cb]' not in out, (work.name, out)
                else:
                    assert out.count(note) == 1, (work.name, out)
                clock = {'default': 4, 'unused4': 0, 'ckmux1': 1, 'ckmux4': 4}[case]
                states = expected(events, clock)
                if case == 'unused4':
                    order = 'clk, a, q'
                    rows = [f'{ck1}{a}' + 'LH'[q] for (ck1, _, a), q in zip(events, states)]
                else:
                    order = f'{names[1]}, {names[4]}, a, q'
                    rows = [f'{ck1}{ck4}{a}' + 'LH'[q] for (ck1, ck4, a), q in zip(events, states)]
                si = (HEADER + 'Device p26v12;\nORDER: ' + order + ';\nVECTORS:\n' +
                      '\n'.join(rows) + '\n')
                (work / 't.si').write_text(si)
                run('csim', ['-l', 't'], work)
                compiled = listing(work)
                assert len(compiled) == len(rows), (work.name, compiled)
                run('csim', ['-fl', 't'], work)
                assert listing(work) == compiled, (work.name, compiled, listing(work))
                # The expected values are compared: a wrong one fails.
                wrong = rows[3][:-1] + ('H' if rows[3][-1] == 'L' else 'L')
                (work / 't.si').write_text(si.replace('\n' + rows[3] + '\n', '\n' + wrong + '\n', 1))
                for flags in ('-l', '-fl'):
                    assert 'user expected' in run('csim', [flags, 't'], work, 1), (work.name, flags)
    print(f'PASS: {checks} runs; PAL26V12 registers clock as the fuse map selects, '
          'and registers without .ckmux are noted')


if __name__ == '__main__':
    main()
