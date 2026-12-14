# SPDX-License-Identifier: BSD-2-Clause
"""Generate two-product equations with both polarities in LAB A."""
from pathlib import Path
import json
import os
import struct
import subprocess
import sys
import tempfile
from jedsim_classic import crc, packet

# Cell count, bit length, order-code packages
DIES = {
    '7032S': (32, 15033, 'LC44 TC44'), '7032AE': (32, 15106, 'LC44 TC44'),
    '7032B': (32, 15464, 'TC44'),
    '7064S': (64, 30609, 'LC44 LC84 TC44 TC100'),
    '7064AE': (64, 30746, 'FC100 LC44 TC44 TC100'),
    '7064B': (64, 31440, 'FC100 TC44 TC100'),
    '7128S': (128, 62703, 'LC84 QC100 QC160 TC100'),
    '7128AE': (128, 62936, 'FC100 TC100 TC144'), '7128B': (128, 64142, 'TC100 TC144'),
    '7160S': (160, 78963, 'LC84 QC160 TC100'), '7192S': (192, 96045, 'QC160'),
    '7256S': (256, 131505, 'QC208 RC208'),
    '7256AE': (256, 131930, 'FC100 FC256 QC208 TC100 TC144'),
    '7256B': (256, 134160, 'FC256 TC100 TC144'),
}

# PIA select offsets, input pins, I/O indices, LC indices and output pins.
ROUTES = {
    (32, 'LC44'): ((1, 6, 10), (2, 29, 28), (0, 1, 2), (0, 1, 2), (4, 5, 6)),
    (32, 'TC44'): ((1, 6, 10), (40, 23, 22), (0, 1, 2), (0, 1, 2), (42, 43, 44)),
    (64, 'FC100'): ((3, 12, 20), (18, 59, 8), (0, 1, 2), (0, 1, 2), (54, 42, 41)),
    (64, 'LC44'): ((4, 12, 22), (32, 31, 14), (0, 2, 3), (0, 2, 3), (12, 11, 9)),
    (64, 'LC84'): ((3, 12, 20), (76, 60, 75), (0, 1, 2), (0, 1, 2), (22, 21, 20)),
    (64, 'TC44'): ((4, 12, 22), (26, 25, 8), (0, 2, 3), (0, 2, 3), (6, 5, 3)),
    (64, 'TC100'): ((3, 12, 20), (80, 60, 79), (0, 1, 2), (0, 1, 2), (14, 13, 12)),
    (128, 'FC100'): ((7, 21, 36), (5, 7, 10), (0, 1, 3), (0, 2, 4), (21, 11, 12)),
    (128, 'LC84'): ((7, 21, 36), (2, 77, 71), (1, 3, 4), (2, 4, 5), (12, 11, 10)),
    (128, 'TC100'): ((7, 21, 36), (90, 81, 73), (0, 1, 3), (0, 2, 4), (2, 1, 100)),
    (128, 'TC144'): ((7, 21, 35), (128, 114, 116), (0, 1, 2), (0, 2, 3), (143, 142, 141)),
    (128, 'QC100'): ((7, 21, 36), (92, 83, 75), (0, 1, 3), (0, 2, 4), (4, 3, 2)),
    (128, 'QC160'): ((7, 21, 35), (142, 132, 134), (0, 1, 2), (0, 2, 3), (160, 159, 158)),
    (160, 'LC84'): ((8, 25, 41), (2, 77, 73), (0, 1, 4), (0, 2, 7), (11, 10, 9)),
    (160, 'TC100'): ((8, 25, 41), (90, 81, 76), (0, 1, 3), (0, 2, 5), (100, 99, 98)),
    (160, 'QC160'): ((8, 25, 41), (142, 132, 122), (0, 1, 2), (0, 2, 4), (158, 153, 152)),
    (192, 'QC160'): ((10, 30, 49), (131, 122, 142), (0, 1, 2), (0, 2, 4), (156, 154, 153)),
    (256, 'FC100'): ((15, 39, 66), (9, 5, 47), (0, 2, 6), (0, 4, 10), (21, 11, 12)),
    (256, 'FC256'): ((14, 39, 65), (10, 56, 28), (0, 1, 2), (0, 2, 4), (35, 36, 69)),
    (256, 'TC100'): ((15, 39, 66), (78, 90, 68), (4, 5, 6), (7, 8, 10), (2, 1, 100)),
    (256, 'TC144'): ((14, 39, 66), (119, 128, 97), (1, 2, 3), (2, 4, 5), (2, 1, 143)),
    (256, 'QC208'): ((14, 39, 65), (192, 181, 201), (0, 1, 2), (0, 2, 4), (153, 154, 159)),
}
ROUTES[256, 'RC208'] = ROUTES[256, 'QC208']


def names():
    for die, (_, _, packages) in DIES.items():
        for pkg in packages.split():
            kind = dict(L='plcc', T='tqfp', Q='pqfp', R='rqfp', F='fbga')[pkg[0]]
            yield 'epm'+die.lower()+kind+pkg[2:], die, pkg


def design(die, pkg, invert=2):
    n, size, _ = DIES[die]
    indices, _, pads, cells, _ = ROUTES[n, pkg]
    count = {32: 32, 64: 64, 128: 96, 160: 100, 192: 120, 256: 160}[n]
    kind = die[4]
    stride = dict(S=13, A=14, B=15)[kind]
    b = list('1' * size)
    pos = 440*n
    for j in range(n):
        code = '1111010000011'
        if j in cells:
            i = cells.index(j)
            code = '0011110001100' if invert & (1 << i) else '0011110000100'
            start = j*440
            b[start+2*i] = b[start+2*((i+1) % 3)+1] = '0'
            b[start+88+2*((i+2) % 3)] = '0'
            b[start+176:start+440] = '0'*264
        b[pos:pos+13] = code
        pos += stride
    for j, selector in enumerate(indices):
        b[pos+selector+(2*j if kind == 'B' else 0)] = '0'
    step = dict(S=6, A=7, B=12)[kind]
    last = size-dict(S=33, A=39, B=55)[kind]
    for j in range(count):
        pos = last-step*(count-1-j)
        b[pos:pos+3] = '111' if j in pads else '001' if kind == 'S' else '100'
        if kind == 'S':
            b[pos+3] = '0'
    if kind == 'S':
        b[-27] = b[-17] = '0'
    else:
        b[-36] = b[-33] = '0'
    return b


def pof(die, pkg, bits):
    data = b'POF\0'+struct.pack('<II', 65536, 6)
    data += packet(1, b'test\0')+packet(2, ('EPM'+die+pkg+'-10\0').encode())
    data += packet(3, b'\0')+packet(5, b'\0\0')
    raw = int(''.join(reversed(bits)), 2).to_bytes((len(bits)+7)//8, 'little')
    data += packet(17, struct.pack('<IHIH', 0, 0, len(bits), 1)+raw)+struct.pack('<HI', 8, 2)
    return data+struct.pack('<H', crc(data))


def vectors(die, pkg, invert=2):
    _, ins, _, _, outs = ROUTES[DIES[die][0], pkg]
    steps = [f'{i:03b}' for i in range(8)]
    expected = []
    for step in steps:
        a = list(map(int, step))*2
        expected.append(''.join('LH'[bool((a[j] and not a[j+1]) or a[j+2]) ^
                                     bool(invert & (1 << j))] for j in range(3)))
    return dict(pins=dict(zip('abcxyz', ins+outs)), inputs=list('abc'), outputs=list('xyz'),
                bidir=[], steps=steps, expect=expected)


def images():
    for name, die, pkg in names():
        Path('m7.pof').write_bytes(pof(die, pkg, design(die, pkg)))
        yield name, vectors(die, pkg)


def check(tool):
    def run(data, *args, error=None):
        Path('m7.pof').write_bytes(data)
        p = subprocess.run([tool, '--equations', '--format=graph-json', *args, 'm7.pof'],
                           text=True, capture_output=True, timeout=10)
        if error:
            assert p.returncode == 2 and error in p.stderr and not p.stdout, (name, p.stderr)
            return
        assert not p.returncode, (name, p.stderr)
        return json.loads(p.stdout)

    for name, die, pkg in names():
        bits = design(die, pkg)
        image = pof(die, pkg, bits)
        g = run(image, '--strict')
        assert g == run(image, '-d', name) == run(image, '-d', 'EPM'+die+pkg)
        assert g['device'] == name and not g['storage']
        assert {p['pin'] for p in g['ports']} == set(vectors(die, pkg)['pins'].values())
        if pkg.startswith('FC'):
            assert all(p['ball'] for p in g['ports'])
        run(image, '-d', 'epm9320lc84', error='mismatch')
        if pkg != DIES[die][2].split()[0]:
            continue
        n = DIES[die][0]
        kind = die[4]
        width = dict(S=13, A=14, B=15)[kind]
        pia = (440+width)*n
        pad = len(bits)-dict(S=33, A=39, B=55)[kind]
        cell = ROUTES[n, pkg][3][0]
        for pos, msg in [(-1, 'global'), (440*n+cell*width, 'mode'),
                         (440*cell+176, 'product'), (440*cell+72, 'expander'),
                         (pia+100, 'PIA'), (pad, 'enable')]:
            mutated = bits.copy()
            mutated[pos] = '0' if mutated[pos] == '1' else '1'
            run(pof(die, pkg, mutated), error=msg)


if __name__ == '__main__':
    tool = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        prev = os.getcwd()
        try:
            os.chdir(tmp)
            check(tool)
        finally:
            os.chdir(prev)
