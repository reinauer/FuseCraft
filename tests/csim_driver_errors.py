# SPDX-License-Identifier: BSD-2-Clause
"""Exercise ABS lookup errors, including the current-directory fallback."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
exe = bindir / ('csim.exe' if os.name == 'nt' else 'csim')
library = bindir.parent / 'share/fusecraft/fusecraft.dl'
with tempfile.TemporaryDirectory(prefix='csim-driver-errors-') as tmp:
    root = Path(tmp)
    nested = root / 'nested'
    nested.mkdir()

    def run(source, diagnostic, path):
        p = subprocess.run([str(exe), '-u', str(library), source], cwd=root,
                           capture_output=True, text=True, timeout=10)
        assert p.returncode == 1, (p.returncode, p.stdout, p.stderr)
        assert diagnostic in p.stdout and path in p.stdout, p.stdout
        assert 'runtime error:' not in p.stderr and 'Sanitizer' not in p.stderr, p.stderr

    run('test.si', '[0001sk]', 'test.abs')
    run('nested/test.si', '[0001sk]', 'nested/test.abs')
    (root / 'test.abs').write_bytes(b'bad')
    run('nested/test.si', '[0009sk]', 'test.abs')
    (nested / 'test.abs').write_bytes(b'bad')
    run('nested/test.si', '[0009sk]', 'nested/test.abs')
