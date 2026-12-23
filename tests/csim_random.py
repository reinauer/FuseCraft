# SPDX-License-Identifier: BSD-2-Clause
"""Test value R follows the original simulator's random sequence."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
suffix = '.exe' if os.name == 'nt' else ''
library = bindir.parent / 'share/fusecraft/fusecraft.dl'
env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))

# What the original CSIM 5.0a lists for these vectors: it seeds its
# generator with 1 and draws once before the first R.
want = ['0000 L', '0000 L', '0001 L', '1100 H', '0011 H', '0001 L',
        '1111 H', '1011 H']

with tempfile.TemporaryDirectory(prefix='csim-random-') as tmp:
    root = Path(tmp)

    def run(tool, *args):
        return subprocess.run([str(bindir / (tool + suffix)), *map(str, args)],
                              cwd=root, env=env, capture_output=True,
                              text=True, timeout=15)

    (root / 'rnd.pld').write_text(
        'Name rnd;\nDevice g16v8;\nPin 2 = a;\nPin 3 = b;\nPin 4 = c;\n'
        'Pin 5 = d;\nPin 19 = y;\ny = a & b # c & d;\n')
    (root / 'rnd.si').write_text(
        'ORDER: a, b, c, d, %1, y;\nVECTORS:\n0000 *\nR000 *\n'
        + 'RRRR *\n' * 5 + '1R1R *\n')
    result = run('cupl', '-a', 'rnd.pld')
    assert result.returncode == 0, result.stdout + result.stderr
    result = run('csim', '-l', 'rnd')
    assert result.returncode == 0, result.stdout + result.stderr
    listing = (root / 'rnd.so').read_text()
    for i, columns in enumerate(want, 1):
        line = '%04d: %s' % (i, columns)
        assert line in listing, (line, listing)
