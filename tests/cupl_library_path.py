# SPDX-License-Identifier: BSD-2-Clause
"""Errors about a device library name the library given with -u or LIBCUPL."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
exe = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')

with tempfile.TemporaryDirectory(prefix='cupl-library-path-') as tmp:
    root = Path(tmp)
    source = root / 'lib.pld'
    source.write_text('Name lib;\nDevice g16v8;\nPin 1 = a;\nPin 19 = y;\ny = a;\n')
    missing = root / 'no-such' / 'custom.dl'
    damaged = root / 'damaged.dl'
    damaged.write_bytes(b'not a device library\n')

    for library in (missing, damaged):
        for how in ('-u', 'LIBCUPL'):
            env = dict(os.environ)
            env.pop('FUSECRAFT_SHARE', None)
            args = [str(exe), '-j', str(source)]
            if how == '-u':
                env.pop('LIBCUPL', None)
                args[1:1] = ['-u', str(library)]
            else:
                env['LIBCUPL'] = str(library)
            result = subprocess.run(args, cwd=root, env=env, capture_output=True,
                                    text=True, timeout=30)
            out = result.stdout + result.stderr
            assert result.returncode != 0, (library, how, out)
            assert library.name in out, (library, how, out)
            assert 'cupl.dl' not in out, (library, how, out)
            assert not (root / 'lib.jed').exists(), (library, how)

print('PASS: library errors name the library given')
