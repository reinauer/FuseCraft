# SPDX-License-Identifier: BSD-2-Clause
"""cupl's console output: plain line ends and one copy of each message.

Lines end in a newline only (the original wrote "\\n\\r", so every line but
the first began with a carriage return).  When the fusemap phase retries
with Espresso, the phases before minimize run again on the same input; their
messages are printed once, on the console and in the listing.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
exe = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')
library = bindir.parent / 'share/fusecraft/fusecraft.dl'
env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))

HEADER = ('Name {name}; Partno x; Date x; Revision 01; Designer x; Company x;\n'
          'Assembly x; Location x;\nDevice g22v10;\n'
          'Pin 1 = clk; Pin 2 = a; Pin 3 = r; Pin 23 = q0; Pin 22 = q1;\n'
          'q0.d = a; q1.d = !a;\nq0.ar = r;\n')
NOTES = ['[0016cb] Please note: no expression assigned to:  q1.ar',
         '[0028cb] Please note: shared term of q0.ar acts on:  q1.ar',
         '[0016cb] Please note: no expression assigned to:  q1.sp',
         '[0028cb] Please note: shared term of q0.sp acts on:  q1.sp']

with tempfile.TemporaryDirectory(prefix='cupl-console-') as tmp:
    root = Path(tmp)

    def run(name, extra):
        (root / f'{name}.pld').write_text(HEADER.format(name=name) + extra)
        result = subprocess.run([str(exe), '-jaxl', f'{name}.pld'], cwd=root, env=env,
                                capture_output=True, timeout=60)
        return result, result.stdout.decode('latin1')

    # a design that fits: no carriage returns at all on POSIX
    result, out = run('fits', 'q0.sp = a;\n')
    assert result.returncode == 0, out
    if os.name != 'nt':
        assert '\r' not in out, repr(out[:200])
    lines = out.replace('\r', '').splitlines()
    assert [l for l in lines if l.startswith('[')] == NOTES, lines

    # two terms for the one-term preset: the fit fails, Espresso retries
    result, out = run('retry', 'q0.sp = a & r # q1;\n')
    lines = out.replace('\r', '').splitlines()
    assert result.returncode != 0, out
    assert any('retrying with Espresso' in l for l in lines), out
    assert [l for l in lines if l.startswith('[') and 'cb]' in l] == NOTES, lines
    phases = [l for l in lines if l in ('preprocess', 'parse', 'expand', 'minimize', 'fusemap')]
    assert phases == ['preprocess', 'parse', 'expand', 'minimize', 'fusemap',
                      'minimize', 'fusemap'], phases
    listing = (root / 'retry.lst').read_text(errors='replace')
    for note in NOTES:
        assert listing.count(note) == 1, (note, listing)
print('ok')
