#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compile full-width AND/OR rows, including the last OR crosspoint."""
import itertools
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog
from defects import fuses


def expected(width, pin, column, registered, inverted, input_pin=6):
    bits = [0] * (200 * width + 104)
    bits[:width] = [1] * width
    bits[column] = 0
    if width == 290:
        bits[190 + 2 * (pin - 51)] = 0
        bits[191 + 2 * (pin - 51)] = 0
    else:
        bits[width - 2] = bits[width - 1] = 0
    if width == 290 and input_pin >= 51:
        # A bidirectional pad used as an input receives a false OE product.
        bits[width + 190:2 * width] = [1] * 100
        bits[width + 190 + 2 * (input_pin - 51)] = 0
    selector = 200 * width + 2 * (pin - 51)
    bits[selector] = 1 - inverted
    bits[selector + 1] = 1 - registered
    return bits


def source(pin, output, inverse, registered, inverted):
    literal = ('!' if inverse else '') + 'a'
    destination = 'q.d' if registered else 'q'
    return (f'Name wide; Device pld9000; pin {pin}=a; '
            f'pin {output}={"!" if inverted else ""}q; '
            f'{destination}={literal}; q.oe={literal};\n')


def wide_library(original, and_width, or_width):
    """Build an independent boundary fixture in the documented DL ABI."""
    entry, = catalog.entries(original)
    records = catalog.records(entry['image'])
    matrix = 200 * (and_width + or_width)
    delta = matrix - 58000
    struct.pack_into('<I', records[3][0], 21, matrix + 104)
    for row in records[6]:
        if int.from_bytes(row[2:4], 'little') == 6:
            row[7:9] = bytes((and_width - 1, and_width - 2))
    for row in records[7]:
        pin = int.from_bytes(row[2:4], 'little')
        if row[4] == 14 and int.from_bytes(row[:2], 'little') == 1:
            row[27:29] = bytes((and_width, or_width))
        for offset in (10, 18, 22):
            value = int.from_bytes(row[offset:offset + 4], 'little')
            if value >= 58000:
                struct.pack_into('<I', row, offset, value + delta)
        column = int.from_bytes(row[14:18], 'little')
        if 190 <= column < 290:
            column = and_width + column - 190
            if pin == 100:
                column = and_width + or_width - (2 if row[4] == 2 else 1)
            struct.pack_into('<I', row, 14, column)
    entry['image'] = binary.image(records)
    return catalog.pack_library([entry])


def main():
    bindir = Path(sys.argv[1]).resolve()
    executable = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')
    default = bindir.parent / 'share/fusecraft/fusecraft.dl'
    archive = devcompile.compile_directory(ROOT / 'devices', ['pld9000'], hardware=False)
    env = dict(os.environ, FUSECRAFT_SHARE=str(default.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='wide-rows-') as temporary:
        work = Path(temporary)
        archival = work / 'archive.dl'
        archival.write_bytes(archive)

        def compile_case(library, text, bits):
            nonlocal checks
            (work / 'wide.pld').write_text(text)
            result = subprocess.run([str(executable), '-jafm0', '-u', str(library), 'wide.pld'],
                                    cwd=work, env=env, capture_output=True, text=True, timeout=30)
            assert result.returncode == 0, (text, result.stdout, result.stderr)
            actual = fuses(work / 'wide.jed')
            assert actual == bits, (text, [(i, a, b) for i, (a, b) in
                                          enumerate(zip(actual, bits)) if a != b][:20])
            checks += 1

        for library in (default, archival):
            for pin, output, inverse, registered, inverted in itertools.product(
                    (6, 50, 100), (51, 75, 100), (0, 1), (0, 1), (0, 1)):
                if pin == output:
                    continue
                compile_case(library, source(pin, output, inverse, registered, inverted),
                             expected(290, output, 2 * (pin - 6) + inverse,
                                      registered, inverted, pin))
        # Both widths are one-byte ABI fields. Exercise the old 200-bit
        # threshold, the 256-byte boundary, and the full 255+255-bit row.
        for and_width, or_width in ((101, 100), (155, 100), (156, 100), (255, 255)):
            fixture = work / 'wide.dl'
            fixture.write_bytes(wide_library(archive, and_width, or_width))
            for inverse, registered, inverted in itertools.product((0, 1), repeat=3):
                compile_case(fixture, source(6, 100, inverse, registered, inverted),
                             expected(and_width + or_width, 100,
                                      and_width - 1 - inverse, registered, inverted))
    print(f'PASS: {checks} complete maps, PLD9000 and 201/255/256/510-bit row boundaries')


if __name__ == '__main__':
    main()
