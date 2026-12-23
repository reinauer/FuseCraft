#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Reject device images whose sizes, sections or fuse counts are out of range."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from devlang import catalog

SECTION_HEADER = 20
SEC_ATTR, SEC_OUTPUT = 3, 11
ATTR_NFUSES = 0x15
ENTRY_SIZE_FIELD = 199 + 18     # first directory entry, image size


def section(image, index):
    count, size, offset = struct.unpack_from('<HHI', image, index * SECTION_HEADER + 4)
    return count, size, offset


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    entry = next(e for e in catalog.entries(library.read_bytes())
                 if e['name'] == 'g22v10')
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    exe = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')

    image = bytes(entry['image'])
    attr = section(image, SEC_ATTR)[2]

    def patched(offset, fmt, value):
        data = bytearray(image)
        struct.pack_into(fmt, data, offset, value)
        return bytes(data)

    cases = [
        ('valid', image, None, 0),
        # A fuse count above the JEDEC limit must not size the fuse map.
        ('fuse-count', patched(attr + ATTR_NFUSES, '<I', 0xffffffff), None, 1),
        # Fitter file records that start beyond the image are rejected
        # before they are read.
        ('output-section', patched(SEC_OUTPUT * SECTION_HEADER + 8, '<I',
                                   len(image) + 1), None, 1),
        ('output-count', patched(SEC_OUTPUT * SECTION_HEADER + 4, '<H',
                                 0xffff), None, 1),
        # An image size far beyond the library must not size an allocation.
        ('image-size', image, 0xfffffff0, 1),
    ]
    with tempfile.TemporaryDirectory(prefix='cupl-fusemap-bounds-') as tmp:
        root = Path(tmp)
        for name, data, size, expected in cases:
            work = root / name
            work.mkdir()
            packed = bytearray(catalog.pack_library([dict(entry, image=data)]))
            if size is not None:
                struct.pack_into('<I', packed, ENTRY_SIZE_FIELD, size)
            custom = work / 'custom.dl'
            custom.write_bytes(packed)
            (work / 'test.pld').write_text(
                'Name test;Device g22v10;Pin 1=clk;Pin 2=a;Pin 23=y;Pin 22=q;'
                'y=a;q.d=!q;')
            result = subprocess.run(
                [str(exe), '-jfm0', '-u', str(custom), 'test.pld'],
                cwd=work, env=env, capture_output=True, text=True, timeout=30)
            output = result.stdout + result.stderr
            assert 'runtime error:' not in output and 'AddressSanitizer' not in output, (name, output)
            if expected == 0:
                assert result.returncode == 0, (name, output)
                assert (work / 'test.jed').exists(), (name, output)
            else:
                assert result.returncode != 0, (name, output)
                assert 'bad library file' in output, (name, output)
                assert not (work / 'test.jed').exists(), (name, output)
    print(f'PASS: {len(cases) - 1} malformed device images rejected')


if __name__ == '__main__':
    main()
