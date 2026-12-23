# SPDX-License-Identifier: BSD-2-Clause
"""csim refuses device library images and absolute files whose counts
reach outside their data, instead of reading past them or allocating
what the counts claim (Coverity taint findings in src/sim/load.c and
src/sim/jedload.c)."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
suffix = '.exe' if os.name == 'nt' else ''
library = bindir.parent / 'share/fusecraft/fusecraft.dl'
env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
env.pop('LIBCUPL', None)

DEVICE = b'p22v10'
PLD = 'Name test;\nDevice p22v10;\npin 2=a;\npin 3=b;\npin 23=y;\ny=a&b;\n'
SI = 'Name test;\nDevice p22v10;\nORDER: a, b, y;\nVECTORS:\n00L\n01L\n10L\n11H\n'


def image_of(data, name):
    """File offset and size of the image of directory entry `name`."""
    for i in range(1000):
        entry = data[199 + 26 * i:199 + 26 * (i + 1)]
        if entry[0x11] & 1 and entry[:16].split(b'\0')[0] == name:
            return struct.unpack_from('<II', entry, 0x12)[::-1]
    raise AssertionError(name)


def patched(data, patch):
    data = bytearray(data)
    offset, size = image_of(data, DEVICE)
    patch(data, offset, size)
    return bytes(data)


def section(data, image, n):
    """(count field offset, records offset) of section n."""
    return image + 20 * n + 4, image + struct.unpack_from('<I', data, image + 20 * n + 8)[0]


def set_section_count(n, count):
    def patch(data, image, size):
        struct.pack_into('<H', data, section(data, image, n)[0], count)
    return patch


def set_header_arrays(count):
    def patch(data, image, size):
        struct.pack_into('<H', data, section(data, image, 3)[1] + 0x27, count)
    return patch


def set_array_terms(count):
    def patch(data, image, size):
        field, nodes = section(data, image, 7)
        for i in range(struct.unpack_from('<H', data, field)[0]):
            if data[nodes + 39 * i + 4] == 0x0e:
                struct.pack_into('<H', data, nodes + 39 * i + 0x1f, count)
    return patch


with tempfile.TemporaryDirectory(prefix='sim-device-bounds-') as tmp:
    work = Path(tmp)

    def run(tool, args, expected, diagnostic=None):
        p = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)], cwd=work,
                           env=env, capture_output=True, text=True, timeout=60)
        out = p.stdout + p.stderr
        assert p.returncode == expected, (tool, args, p.returncode, out)
        assert diagnostic is None or diagnostic in out, (args, diagnostic, out)
        assert 'runtime error:' not in out and 'Sanitizer' not in out, out
        return out

    (work / 'test.pld').write_text(PLD)
    (work / 'test.si').write_text(SI)
    run('cupl', ['-ja', '-u', library, 'test.pld'], 0)
    good = library.read_bytes()
    lib = work / 'bad.dl'
    pins = set_section_count(6, 0x3000)         # pins past the image
    nodes = set_section_count(7, 0xffff)        # nodes beyond any device
    links = set_section_count(10, 0x2000)       # connections past the image
    arrays = set_header_arrays(0xffff)          # term table beyond any device
    terms = set_array_terms(0xffff)             # product rows beyond any device
    # csim reads a section when it needs it: the .abs path (-j writes the
    # JEDEC vectors, which need the pins), and the JEDEC decoder (-f).
    for flags, patches in (('-ju', (pins, links, arrays)),
                           ('-fu', (pins, nodes, links, arrays, terms))):
        lib.write_bytes(good)
        run('csim', [flags, lib, 'test'], 0, '0004: 11H')
        for patch in patches:
            lib.write_bytes(patched(good, patch))
            run('csim', [flags, lib, 'test'], 1, '[0006s')

    # Absolute file: header strings and a frame claiming more than the file
    lib.write_bytes(good)
    abs_file = work / 'test.abs'
    data = bytearray(abs_file.read_bytes())
    nsyms, extra = struct.unpack_from('<H', data, 4)[0], struct.unpack_from('<H', data, 0x81)[0]
    frame = 0x83 + extra + 0x40 * nsyms
    big_frame = bytearray(data)
    struct.pack_into('<HH', big_frame, frame + 4, 0xffff, 0xffff)  # nvars, nrows
    abs_file.write_bytes(big_frame)
    run('csim', ['-u', lib, 'test'], 1, '[0031s')
    big_extra = bytearray(data)
    struct.pack_into('<H', big_extra, 0x81, 0xffff)
    abs_file.write_bytes(big_extra)
    run('csim', ['-u', lib, 'test'], 1, '[0031s')
    abs_file.write_bytes(data[:frame + 12 + 4])                    # truncated rows
    run('csim', ['-u', lib, 'test'], 1, '[0031s')
    abs_file.write_bytes(data)
    run('csim', ['-u', lib, 'test'], 0, '0004: 11H')
print('ok')
