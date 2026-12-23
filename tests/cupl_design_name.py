# SPDX-License-Identifier: BSD-2-Clause
"""Reject design names that are unsafe as output filenames."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
exe = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')
library = bindir.parent / 'share/fusecraft/fusecraft.dl'
env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))

with tempfile.TemporaryDirectory(prefix='cupl-design-name-') as tmp:
    root = Path(tmp)
    source = root / 'name.pld'

    def run():
        return subprocess.run([str(exe), '-j', str(source)], cwd=root,
                              env=env, capture_output=True, text=True,
                              timeout=15)

    for name in ('CON', 'con.txt', 'LPT1', 'a*b', 'a?b', 'a/b', 'bad.'):
        source.write_text(
            f'Name {name};\nDevice g16v8;\nPin 1 = a;\nPin 19 = y;\ny = a;\n')
        result = run()
        assert result.returncode != 0, (name, result.stdout, result.stderr)
        assert 'invalid or duplicate header name' in result.stdout, name
        # Windows reports reserved device names such as CON.jed as existing,
        # so the directory is listed instead.
        assert not list(root.rglob('*.jed')), (name, list(root.rglob('*.jed')))

    # blanks in front of the ';' are not part of the name
    for statement in ('Name valid_name;', 'Name     valid_name ;', 'Name valid_name\t;'):
        (root / 'valid_name.jed').unlink(missing_ok=True)
        source.write_text(
            statement + '\nDevice g16v8;\nPin 1 = a;\n'
            'Pin 19 = y;\ny = a;\n')
        result = run()
        assert result.returncode == 0, (statement, result.stdout + result.stderr)
        assert (root / 'valid_name.jed').exists(), statement
