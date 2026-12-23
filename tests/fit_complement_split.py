#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""xc95fit and max7fit split a wide product of sums through its complement.

ready = (a0 # b0) & (a1 # b1) & ... : every lane has one of its two
sources. cupl writes it as the complement of a sum of one term per lane
(!ready = !a0 & !b0 # ...). With more lanes than a function block or
LAB reads inputs, the function must be split; its own cover has 2^n
terms, its complement's n. The split by inputs moves the inputs of a
few lanes into one node from the complement's cover, and the macrocell
inverter gives back ready: two or three macrocells, where expansion
around single inputs took 8 to 22.

The fitters compare the fitted map with the design themselves (xc95fit
checks the mapping, max7fit reads the POF back); a fit that differs
fails.

Usage: fit_complement_split.py <bindir>
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HEADER = 'Name lanes; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\nDevice %s;\n'

# device, lanes (twice as many inputs), most macrocells, the line the fitter prints
CASES = [
    ('xc95144xltq100', 30, 3, r'(\d+) macrocells, \d+ product terms; \S+ written'),
    ('xc95108pc84', 20, 3, r'(\d+) macrocells, \d+ product terms; \S+ written'),
    ('epm7128splcc84', 20, 6, r'(\d+)/128 logic cells'),
]


def design(device, lanes):
    pins = ''.join(f'pin = a{i};\npin = b{i};\n' for i in range(lanes))
    terms = '\n    # '.join(f'!a{i} & !b{i}' for i in range(lanes))
    return HEADER % device + pins + 'pin = ready;\n!ready = ' + terms + ';\n'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    with tempfile.TemporaryDirectory(prefix='fit-complement-') as temp:
        for device, lanes, most, pattern in CASES:
            work = Path(temp) / device
            work.mkdir()
            (work / 'lanes.pld').write_text(design(device, lanes))
            exe = bindir / ('cupl' + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), '-jx', '-u', str(library), 'lanes.pld'], cwd=work, env=env,
                               capture_output=True, text=True, timeout=600)
            out = p.stdout + p.stderr
            assert p.returncode == 0, (device, out[-3000:])
            m = re.search(pattern, out)
            assert m, (device, out[-3000:])
            cells = int(m.group(1))
            print(f'{device}: {2 * lanes} inputs, {cells} macrocells')
            assert cells <= most, (device, cells, out[-3000:])
    print('PASS: fit_complement_split')
    return 0


if __name__ == '__main__':
    sys.exit(main())
