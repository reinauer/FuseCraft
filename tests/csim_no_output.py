# SPDX-License-Identifier: BSD-2-Clause
"""Simulate an input-only design without logic frames."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
suffix = '.exe' if os.name == 'nt' else ''
library = bindir.parent / 'share/fusecraft/fusecraft.dl'
env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))

with tempfile.TemporaryDirectory(prefix='cupl-name-empty-') as tmp:
    root = Path(tmp)

    def run(tool, *args):
        return subprocess.run([str(bindir / (tool + suffix)), *map(str, args)],
                              cwd=root, env=env, capture_output=True,
                              text=True, timeout=15)

    (root / 'empty.pld').write_text(
        'Name empty;\nDevice g16v8;\nPin 1 = a;\nPin 2 = b;\n')
    (root / 'empty.si').write_text('ORDER: a,b;\nVECTORS:\n0 0\n1 1\n')
    result = run('cupl', '-a', 'empty.pld')
    assert result.returncode == 0, result.stdout + result.stderr
    result = run('csim', '-l', 'empty')
    assert result.returncode == 0, result.stdout + result.stderr
    assert '0001: 00' in result.stdout and '0002: 11' in result.stdout
