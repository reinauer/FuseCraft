# SPDX-License-Identifier: BSD-2-Clause
"""csim rejects device library entries whose counts or sizes do not fit.

A connection table count that runs past the end of the device image used
to be walked record by record beyond the image; an image size of several
gigabytes was allocated before the read failed.  Both are bad library
files now, while the unchanged library still simulates the design.
"""
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
suffix = '.exe' if os.name == 'nt' else ''
cupl = bindir / ('cupl' + suffix)
csim = bindir / ('csim' + suffix)
library = bindir.parent / 'share/fusecraft/fusecraft.dl'
examples = Path(__file__).resolve().parent.parent / 'doc/help/examples'

DL_HEADER_SIZE = 199
DL_ENTRY_SIZE = 26
SECTION_HEADER_SIZE = 20
SEC_CONNECTIONS = 10


def entry_offset(image, name):
    for i in range(1000):
        at = DL_HEADER_SIZE + i * DL_ENTRY_SIZE
        if image[at + 0x11] & 1 and image[at:at + 16].split(b'\0')[0] == name:
            return at
    raise AssertionError(f'{name!r} is not in the library')


def run(exe, args, cwd, status):
    p = subprocess.run([str(exe)] + args, cwd=cwd, capture_output=True,
                       text=True, timeout=60)
    assert p.returncode == status, (args, p.returncode, p.stdout, p.stderr)
    assert 'runtime error:' not in p.stderr and 'Sanitizer' not in p.stderr, p.stderr
    return p.stdout


with tempfile.TemporaryDirectory(prefix='sim-shared-library-') as tmp:
    work = Path(tmp)
    for ext in ('.pld', '.si'):
        shutil.copy(examples / ('counter' + ext), work / ('counter' + ext))
    run(cupl, ['-ja', '-u', str(library), 'counter.pld'], work, 0)
    device = (work / 'counter.abs').read_bytes()[0x65:0x75].split(b'\0')[0]
    run(csim, ['-u', str(library), 'counter'], work, 0)

    original = (library).read_bytes()
    entry = entry_offset(original, device)
    size, offset = struct.unpack_from('<II', original, entry + 0x12)

    # connection table count far beyond the image
    image = bytearray(original)
    struct.pack_into('<H', image, offset + SEC_CONNECTIONS * SECTION_HEADER_SIZE + 4, 0xffff)
    (work / 'connections.dl').write_bytes(image)
    text = run(csim, ['-u', 'connections.dl', 'counter'], work, 1)
    assert '[0006sa] bad library file:' in text, text

    # an image size no library has
    image = bytearray(original)
    struct.pack_into('<I', image, entry + 0x12, 0xfffffff0)
    (work / 'size.dl').write_bytes(image)
    text = run(csim, ['-u', 'size.dl', 'counter'], work, 1)
    assert '[0012sk] bad library file:' in text, text
