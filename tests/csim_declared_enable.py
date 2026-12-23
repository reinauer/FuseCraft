#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""A declared output enable pin that no vector drives is unknown in both
simulations.

Registered PALs and GALs enable their registered outputs from a
dedicated /OE pin (pin 11 on 20-pin parts, pin 13 on 24-pin parts).  The
simulation of the compiled design treats a pin that the .pld declares
as one of its inputs: unknown until a vector drives it, so the outputs
it enables are X.  csim -f gave every dedicated enable pin its enabling
level before the first vector, declared or not, and showed the register
values instead.  It now does that only for a pin the design does not
declare, which both simulations leave enabled (as does csim -f on a
fuse map without a .pld file).

Each device runs with the enable pin undeclared, declared and driven
(enabled, then disabled), and declared but left out of ORDER.  The same
vectors run through csim and csim -f, which must agree with each other
and with the expected values.  A combinational output of the P16R4 is
not enabled from the pin and keeps its value throughout.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HEADER = ('Name t; Partno x; Date x; Revision 1; Designer x; Company x; '
          'Assembly x; Location x;\n')
# device: clock pin, data pin, enable pin, registered output, combinational output
DEVICES = {
    'p16r8': (1, 2, 11, 19, None), 'g16v8': (1, 2, 11, 19, None),
    'f18v8z': (1, 2, 11, 19, None), 'p16r4': (1, 2, 11, 15, 19),
    'g20v8': (1, 2, 13, 22, None), 'p20r8': (1, 2, 13, 22, None),
}
# clk, a, oe for the driven case (pin oe = !oe: 1 drives the pin low and enables)
VECTORS = [('C', 1, 1), ('C', 0, 1), ('C', 1, 1), ('C', 1, 0), ('C', 0, 0), ('C', 0, 1)]


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='csim-declared-enable-') as temp:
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

        def check(work, si, lines):
            (work / 't.si').write_text(si)
            run('csim', ['-l', 't'], work)
            compiled = listing(work)
            assert len(compiled) == len(lines), (work.name, compiled)
            run('csim', ['-fl', 't'], work)
            assert listing(work) == compiled, (work.name, compiled, listing(work))
            # The expected values are compared: a wrong one fails.
            k = 2
            wrong = lines[k][:-1] + ('L' if lines[k][-1] != 'L' else 'H')
            (work / 't.si').write_text(si.replace('\n' + lines[k] + '\n', '\n' + wrong + '\n', 1))
            for flags in ('-l', '-fl'):
                assert 'user expected' in run('csim', [flags, 't'], work, 1), (work.name, flags)

        for device, (clk, a, oe, q, y) in DEVICES.items():
            for case in ('undeclared', 'driven', 'undriven'):
                work = root / f'{device}-{case}'
                work.mkdir()
                body = f'Device {device};\npin {clk} = clk; pin {a} = a; pin {q} = q;\n'
                if case != 'undeclared':
                    body += f'pin {oe} = !oe;\n'
                if y:
                    body += f'pin {y} = y;\ny = a;\n'
                body += 'q.d = a;\n'
                (work / 't.pld').write_text(HEADER + body)
                run('cupl', ['-ja', 't.pld'], work)
                names = ['clk', 'a'] + (['oe'] if case == 'driven' else []) + ['q'] + \
                    (['y'] if y else [])
                lines = []
                for ck, level, enable in VECTORS:
                    if case == 'undriven':
                        pad = 'X'
                    elif case == 'driven' and not enable:
                        pad = 'Z'
                    else:
                        pad = 'LH'[level]
                    line = f'{ck}{level}' + (str(enable) if case == 'driven' else '') + pad
                    if y:
                        line += 'LH'[level]
                    lines.append(line)
                si = (HEADER + f'Device {device};\nORDER: {", ".join(names)};\nVECTORS:\n' +
                      '\n'.join(lines) + '\n')
                check(work, si, lines)
            # Without a .pld file, an undriven enable pin enables.
            work = root / f'{device}-raw'
            work.mkdir()
            (work / 'x.jed').write_bytes((root / f'{device}-undeclared' / 't.jed').read_bytes())
            rows = [f'{ck}{level}' + 'LH'[level] for ck, level, _ in VECTORS]
            (work / 'x.si').write_text(f'ORDER: P{clk}, P{a}, P{q};\nVECTORS:\n' +
                                       '\n'.join(rows) + '\n')
            run('csim', ['-fl', device, 'x'], work)
    print(f'PASS: {checks} runs; declared enable pins that no vector drives are unknown')


if __name__ == '__main__':
    main()
