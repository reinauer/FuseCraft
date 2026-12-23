# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, FuseCraft team
"""A compilation that fails leaves an existing JEDEC file as it was.

cupl, fit1502 and xc95fit write the fuse map under a temporary name and put
it in place only when the run succeeds.  Every case below first compiles a
good design, then a failing one with the same output name, and checks that
the exit status is an error, that the earlier file is still there byte for
byte and that no temporary file is left behind.  The EP1800 case fails
while the fuse map is built, after the file has been created.  A directory
in the way of the temporary file stands for a disk that cannot be written.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
suffix = '.exe' if os.name == 'nt' else ''
library = bindir.parent / 'share/fusecraft/fusecraft.dl'
env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent),
           PATH=str(bindir) + os.pathsep + os.environ.get('PATH', ''))
env.pop('SOURCE_DATE_EPOCH', None)

HEADER = ('Name t; PartNo 0; Date 0; Revision 0; Designer x; Company x; '
          'Assembly x; Location x;\n')


def cupl(root, source):
    return subprocess.run([str(bindir / ('cupl' + suffix)), '-j', source], cwd=root, env=env,
                          capture_output=True, text=True, timeout=300,
                          stdin=subprocess.DEVNULL)


def write(root, name, device, body):
    (root / name).write_text(f'{HEADER}Device {device};\n{body}\n')


def check(root, jed, good, bad, message, block=False):
    """good compiles and writes jed; bad fails with message and keeps it"""
    write(root, 'design.pld', *good)
    result = cupl(root, 'design.pld')
    assert result.returncode == 0, result.stdout + result.stderr
    before = (root / jed).read_bytes()
    assert b'\x03' in before, before[:200]
    write(root, 'design.pld', *bad)
    if block:
        (root / (jed + '.new')).mkdir()
    result = cupl(root, 'design.pld')
    output = result.stdout + result.stderr
    assert result.returncode != 0, output
    assert message in output, (message, output)
    assert (root / jed).read_bytes() == before, (jed, output)
    if block:
        (root / (jed + '.new')).rmdir()
    left = [p.name for p in root.iterdir() if p.name.endswith('.new')]
    assert not left, left


CASES = [
    # cupl, an error of the source
    ('t.jed', ('g22v10', 'pin 2 = a; pin 3 = b; pin 23 = y; y = a & b;'),
     ('g22v10', 'pin 2 = a; pin 3 = b; pin 23 = y; y = a & ;'), 'invalid syntax', False),
    # cupl, too many product terms
    ('t.jed', ('g16v8', 'pin [2..5] = [a0..3]; pin 12 = y; y = a0 & a1;'),
     ('g16v8', 'pin [2..9] = [a0..7]; pin 12 = y; y = a0$a1$a2$a3$a4$a5$a6$a7;'),
     'excessive number of product terms', False),
    # cupl, an error found while the fuse map is built
    ('t.jed', ('ep1800', 'pin 14 = a; pin 2 = x; pin 3 = y; x = a; y = x;'),
     ('ep1800', 'pin 14 = a; pin 2 = x; pin 23 = y; x = a; y = x;'),
     'invalid local feedback', False),
    # cupl, the file cannot be written
    ('t.jed', ('g22v10', 'pin 2 = a; pin 3 = b; pin 23 = y; y = a & b;'),
     ('g22v10', 'pin 2 = a; pin 3 = b; pin 23 = y; y = a # b;'), 'could not open', True),
    # fit1502, the design does not fit
    ('design.jed', ('f1502plcc44', 'pin 4 = a; pin 5 = b; pin 6 = y; y = a & b;'),
     ('f1502plcc44', 'pin 43 = clk; pin 4 = a;\n' + ''.join(
         f'pinnode = q{i};\nq{i}.d = !q{i} & a;\nq{i}.ck = clk;\n' for i in range(40))),
     'Design does not fit', False),
    # fit1502, the file cannot be written
    ('design.jed', ('f1502plcc44', 'pin 4 = a; pin 5 = b; pin 6 = y; y = a & b;'),
     ('f1502plcc44', 'pin 4 = a; pin 5 = b; pin 6 = y; y = a # b;'), 'cannot write', True),
    # xc95fit, the file cannot be written
    ('design.jed', ('xc9536xlpc44', 'pin 1 = a; pin 3 = b; pin 2 = y; y = a & b;'),
     ('xc9536xlpc44', 'pin 1 = a; pin 3 = b; pin 2 = y; y = a # b;'), 'cannot write', True),
]

for jed, good, bad, message, block in CASES:
    with tempfile.TemporaryDirectory(prefix='jed-kept-') as tmp:
        check(Path(tmp), jed, good, bad, message, block)
