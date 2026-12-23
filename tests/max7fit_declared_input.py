#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""max7fit keeps an input pin whose logic cancels out.

y = a & (x $ x) reads no x once cupl has reduced it. The pin the design
declares for x stays an input of the fit: the .fit report lists it, and
no other signal of the design takes it, also when the fitter would have
placed one there. jedsim --project --validate reads the POF back into a
project and proves it equivalent.

Where one map reads a pin that the other leaves unused, jedcompare
drives it for both: the pin of x, read by a register that can never
change (q.d = x & q, from power-up 0), is no interface difference to a
map without it.

Usage: max7fit_declared_input.py <bindir>
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HEADER = 'Name t; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\nDevice %s;\n'
CANCEL = 'pin 4 = a; pin 5 = x; pin 6 = b; pin 24 = y; pin 25 = z;\ny = a & (x $ x);\nz = a & b;\n'
# with no pin numbers for the outputs, the fitter places them; one of them
# took pin 5 before
FREE = 'pin 4 = a; pin 5 = x; pin 6 = b;\npin = [w0..23];\n[w0..23] = a & (x $ x) # b;\n'
PLAIN = 'pin 4 = a; pin 5 = x; pin 6 = b; pin 43 = clk; pin 24 = y;\ny = a & b;\n'
READER = PLAIN.replace('y = a & b;', 'pinnode = q;\nq.d = x & q; q.ck = clk;\ny = a & b # q;')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='max7fit-declared-') as temp:
        root = Path(temp)
        serial = 0

        def run(tool, args, cwd, code=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=cwd, env=env,
                               capture_output=True, text=True, timeout=600)
            out = p.stdout + p.stderr
            assert code is None or p.returncode == code, (tool, args, p.returncode, out[-3000:])
            checks += 1
            return out

        def fit(device, body):
            nonlocal serial
            serial += 1
            work = root / f'fit{serial}'
            work.mkdir()
            (work / 't.pld').write_text(HEADER % device + body)
            run('cupl', ['-jx', '-u', library, 't.pld'], work)
            return work

        def pins(work):
            # signal, pin of each line of the .fit report
            report = (work / 't.fit').read_text(errors='replace')
            return re.findall(r'^(\S+)\s+(\d+)\s', report, re.M)

        for device in ('epm7032splcc44', 'epm7064splcc44'):
            work = fit(device, CANCEL)
            report = (work / 't.fit').read_text(errors='replace')
            assert re.search(r'^x\s+5\s+input\s*$', report, re.M), (device, report)
            out = run('jedsim', ['-u', library, '--project', root / f'{device} project', '--validate',
                                 work / 't.pof'], root)
            assert out.startswith('PASS'), (device, out)

            work = fit(device, FREE)
            owners = [name for name, pin in pins(work) if pin == '5']
            assert owners == ['x'], (device, owners)

        plain = fit('epm7032splcc44', PLAIN) / 't.pof'
        reader = fit('epm7032splcc44', READER) / 't.pof'
        for args in ((plain, reader), (reader, plain)):
            out = run('jedcompare', ['-u', library, '--sequential', *args], root)
            assert 'Equivalent' in out and 'Different pin interfaces' not in out, (args, out)
        # an input against an output is still an interface difference
        driver = fit('epm7032splcc44', PLAIN.replace('pin 5 = x;', 'pin 5 = x;\nx = a;'))
        out = run('jedcompare', ['-u', library, '--sequential', plain, driver / 't.pof'], root, 1)
        assert 'Different pin interfaces: P5' in out, out
    print(f'PASS: {checks} max7fit declared input checks')
    return 0


if __name__ == '__main__':
    sys.exit(main())
