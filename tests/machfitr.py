#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""cupl -j fits MACH designs with the machfitr built next to it."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from defects import fuses

bindir = Path(sys.argv[1]).resolve()
suffix = '.exe' if os.name == 'nt' else ''
compiler = bindir / ('cupl' + suffix)
if not (bindir / ('machfitr' + suffix)).is_file():
    print('machfitr was not built')
    sys.exit(77)
library = bindir.parent / 'share/fusecraft/fusecraft.dl'
env = dict(os.environ, LIBCUPL=str(library))
for key in ('FUSECRAFT_SHARE', 'FUSECRAFT_FITTERS', 'FITTERDIR'):
    env.pop(key, None)

HEADER = ('Name t; PartNo 1; Date 1/1/26; Revision 1; Designer x; Company x;\n'
          'Assembly x; Location x; Device {};\n')
COMBINATORIAL = '''PIN = a; PIN = b; PIN = c; PIN = d;
PIN = y; PIN = z;
y = a & b # c;
z = a $ d;
'''
# MACH 1 and 2 registers take their clock from a dedicated clock pin only.
BAD_CLOCK = '''PIN 2 = a; PIN 3 = b; PIN 4 = c;
PIN = q;
q.d = a & !b;
q.ck = c;
'''
FUSES = {'mach110': 6504, 'mach210': 12832, 'mach435': 54096,
         'mach446': 54096, 'mach465': 121152}

with tempfile.TemporaryDirectory(prefix='machfitr ') as tmp:
    work = Path(tmp)

    def compile_design(device, body):
        (work / 'test.pld').write_text(HEADER.format(device) + body)
        jed = work / 'test.jed'
        if jed.exists():
            jed.unlink()
        result = subprocess.run([str(compiler), '-j', 'test.pld'], cwd=work, env=env,
                                capture_output=True, timeout=120)
        return result, (result.stdout + result.stderr).decode(errors='replace'), jed

    for device, count in FUSES.items():
        result, output, jed = compile_design(device, COMBINATORIAL)
        assert result.returncode == 0, (device, output)
        assert 'machfitr' in output, (device, output)
        bits = fuses(jed)
        assert len(bits) == count, (device, len(bits))
        assert len(set(bits)) == 2, (device, 'all fuses equal')

    result, output, jed = compile_design('mach210', BAD_CLOCK)
    assert result.returncode != 0, output
    assert 'clock must use a dedicated clock pin' in output, output
    assert 'Fitter could not fit design' in output, output
    assert not jed.exists()

print(f'{len(FUSES)} MACH devices fitted by machfitr')
