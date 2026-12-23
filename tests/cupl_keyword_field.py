# SPDX-License-Identifier: BSD-2-Clause
"""Invalid field members must not turn parser recovery into an internal error."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
exe = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')
library = bindir.parent / 'share/fusecraft/fusecraft.dl'
env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))

with tempfile.TemporaryDirectory(prefix='cupl-field-keyword-') as tmp:
    root = Path(tmp)
    source = root / 'field.pld'
    for word in ('Field', 'Name', 'Sequence', 'Pinnode'):
        source.write_text(
            'Name P; Device g22v10;\n'
            'Pin 2 = a; Pin 3 = b; Pin 23 = y;\n'
            f'Pin 5 = {word};\nField f = [{word},b];\ny = f:3;\n')
        result = subprocess.run([str(exe), '-a', str(source)], cwd=root,
                                env=env, capture_output=True, text=True,
                                timeout=15)
        assert result.returncode != 0, (word, result.stdout, result.stderr)
        assert '[0007ca]' in result.stdout, (word, result.stdout)
        assert '[1033ca]' not in result.stdout, (word, result.stdout)
