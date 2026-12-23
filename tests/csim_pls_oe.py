#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PLS155/157/159 registers without pin 11 are enabled in both simulations.

The registered outputs of the Signetics PLS155, PLS157 and PLS159 are
enabled by a bank control that cupl leaves "pin controlled": the output
is driven while /OE (pin 11) is low (1990 PLD Data Handbook, PLS155
flip-flop truth table: OE H gives Hi-Z).  The decoder reads pin 11
through that control term like an array input.  csim -f left an
undriven input unknown there, so a design that does not declare pin 11
showed every registered output as X, although its registers were
clocked correctly (a combinational output reading them was right).  ABS
simulation leaves such outputs enabled, as an omitted output enable does
on every device, and csim -f now does too.

Each device runs JK and D storage and a combinational output with pin 11
undeclared, declared and driven, and declared but left out of ORDER (X
in both simulations).  The same vectors run through csim and csim -f,
which must agree with each other and with the expected values.  The
registers start low (the data sheet gives no power-up state); their
pads show inverted Q, so they start high.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HEADER = ('Name t; Partno x; Date x; Revision 1; Designer x; Company x; '
          'Assembly x; Location x;\n')
# device: two registers, one combinational output
DEVICES = {'f155': (17, 15, 12), 'f157': (18, 13, 12), 'f159': (19, 12, 6)}
# clk, a, b
VECTORS = ['000', 'C10', 'C01', 'C11', 'C01', 'C01', 'C11', '011', 'C00']


def expected(enabled):
    """Pad levels: q0 follows a, q1 follows q0, y = q0 & b.  cupl
    compensates the inverting register output, so the pads carry the
    equations' values; they start high, from Q low."""
    q0 = q1 = 1
    rows = []
    for v in VECTORS:
        a, b = int(v[1]), int(v[2])
        if v[0] == 'C':
            q0, q1 = a, q0
        pads = ('LH'[q0] + 'LH'[q1]) if enabled else 'XX'
        rows.append((v, pads, 'LH'[q0 & b]))
    return rows


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='csim-pls-oe-') as temp:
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

        for device, (r0, r1, y) in DEVICES.items():
            for storage in ('jk', 'd'):
                for oe in ('undeclared', 'driven', 'undriven'):
                    work = root / f'{device}-{storage}-{oe}'
                    work.mkdir()
                    body = (f'Device {device};\npin 1 = clk; pin 2 = a; pin 3 = b;\n'
                            f'pin {r0} = q0; pin {r1} = q1; pin {y} = y;\n')
                    if oe != 'undeclared':
                        body += 'pin 11 = !oe;\n'
                    if storage == 'jk':
                        body += 'q0.j = a; q0.k = !a; q1.j = q0; q1.k = !q0;\n'
                    else:
                        body += 'q0.d = a; q1.d = q0;\n'
                    body += 'y = q0 & b;\n'
                    (work / 't.pld').write_text(HEADER + body)
                    run('cupl', ['-ja', 't.pld'], work)
                    rows = expected(oe != 'undriven')
                    if oe == 'driven':
                        order = 'clk, oe, a, b, q0, q1, y'
                        lines = [v[0] + '1' + v[1:] + pads + out for v, pads, out in rows]
                    else:
                        order = 'clk, a, b, q0, q1, y'
                        lines = [v + pads + out for v, pads, out in rows]
                    si = (HEADER + f'Device {device};\nORDER: {order};\nVECTORS:\n' +
                          '\n'.join(lines) + '\n')
                    (work / 't.si').write_text(si)
                    run('csim', ['-l', 't'], work)
                    compiled = listing(work)
                    assert len(compiled) == len(lines), (work.name, compiled)
                    run('csim', ['-fl', 't'], work)
                    assert listing(work) == compiled, (work.name, compiled, listing(work))
                    # The expected values are compared: a wrong one fails.
                    wrong = lines[3][:-1] + ('H' if lines[3][-1] == 'L' else 'L')
                    (work / 't.si').write_text(si.replace('\n' + lines[3] + '\n', '\n' + wrong + '\n', 1))
                    for flags in ('-l', '-fl'):
                        assert 'user expected' in run('csim', [flags, 't'], work, 1), (work.name, flags)
            # Without a .pld file, an undriven P11 enables as well.
            work = root / f'{device}-raw'
            work.mkdir()
            source = root / f'{device}-jk-undeclared' / 't.jed'
            (work / 'x.jed').write_bytes(source.read_bytes())
            rows = expected(True)
            (work / 'x.si').write_text(f'ORDER: P1, P2, P3, P{r0}, P{r1}, P{y};\nVECTORS:\n' +
                                       '\n'.join(v + pads + out for v, pads, out in rows) + '\n')
            run('csim', ['-fl', device, 'x'], work)
    print(f'PASS: {checks} runs; PLS registered outputs without pin 11 are enabled')


if __name__ == '__main__':
    main()
