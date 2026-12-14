# SPDX-License-Identifier: BSD-2-Clause
"""Generate separate direct paths through the four MAX 9000 rows."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from jedsim_classic import packet, crc

PARTS = ('epm9320lc84', 'epm9320rc208', 'epm9320gc280', 'epm9320bc356',
         'epm9320alc84', 'epm9320arc208', 'epm9320abc356')
BALLS = {'gc280': 'V10 V17 U10 W2 D18 G16 J16 L17',
         'bc356': 'AD13 AD1 AF14 AC24 G5 J2 M3 P3'}


def pins(part):
    return dict(zip('cabdyzuv', (1, 13, 84, 72, 27, 23, 20, 17) if part.endswith('84') else
                    (182, 153, 183, 4, 117, 124, 129, 135)))


def design(part, controls=False):
    enhanced = part.startswith('epm9320a')
    b = bytearray([1]) * (201567 if enhanced else 201551)
    for i in range(320):
        base = 182400 + 24*i
        b[base:base+14] = bytes(map(int, '11010100000110'))
    for pad in range(164):
        if pad < 64:
            bank, slot = divmod(pad, 16)
            base = 194040 + 41*pad
            bonded = slot in (8, 9, 12, 13)
            if part.endswith('208'):
                bonded = slot not in (range(8) if bank == 0 else range(7 if bank == 2 else 6))
                if bank == 0:
                    bonded &= slot != 10
                else:
                    bonded &= slot not in (14, 15) and (bank == 2 or slot != 7)
        else:
            base = 196664 + 48*(pad-64)
            bonded = (pad-64) % 20 in (2, 3, 6, 7, 14, 15, 18, 19) or part.endswith('208')
        b[base] = b[base+1] = 0
        if bonded or part[-5:] in BALLS:
            b[base+27] = b[base+28] = 0
    b[201541] = 0  # clock
    for row, (lab, tap) in enumerate([(0, 32), (5, 32), (11, 34), (17, 33)]):
        cell = lab*16+8
        pad = 194040 + 41*(16*row+8)
        b[pad+27] = 1
        b[pad+tap] = 0
        cfg = 182400+24*cell
        b[cfg:cfg+15] = bytes(map(int, '110100010000000'))
        # Each tuple names a product and its direct source.
        products = [(1, (row+1) % 3)]
        if controls:
            if row == 0:
                b[cfg+9] = 1
                products.append((0, 0))
            if row == 1:
                b[cfg+2] = 1
                products.append((2, 1))
            if row == 2:
                b[cfg+4] = 1
                products.append((4, 2))
            if row == 3:
                products.append((3, 0))
        for term, source in products:
            local, line, bus = [(189, 62, 0), (130, 42, 2), (148, 48, 3)][source]
            b[cell*570 + term*114 + line] = 0
            b[190080 + lab*198 + local] = 0
            b[201464 + row*4 + bus] = 0
    return b


def pof(part, b, security=0):
    name = part.upper() + '-15'
    data = b'POF\0' + struct.pack('<II', 65536, 6)
    data += packet(1, b'fixture\0') + packet(2, name.encode()+b'\0') + packet(3, b'\0')
    data += packet(5, struct.pack('<H', security))
    raw = int(b.translate(bytes.maketrans(b'\0\1', b'01'))[::-1], 2).to_bytes((len(b)+7)//8, 'little')
    data += packet(17, struct.pack('<IHIH', 0, 3, len(b), 1)+raw)
    data += struct.pack('<HI', 8, 2)
    return data + struct.pack('<H', crc(data))


def vectors(part, controls):
    q = [0]*4
    steps, expect = [], []
    for n in range(8):
        a, b, d = map(int, f'{n:03b}')
        for clk in (0, 1):
            if clk:
                q[0] = b ^ (a if controls else 0)
                q[1] = d
                q[2] = a
                if not controls or a:
                    q[3] = b
            if controls and b:
                q[1] = 0
            if controls and d:
                q[2] = 1
            steps.append(f'{clk}{a}{b}{d}')
            expect.append(''.join('LH'[v] for v in q))
    return dict(pins=pins(part), inputs=list('cabd'), outputs=list('yzuv'), bidir=[],
                steps=steps, expect=expect)


def images():
    for part in PARTS:
        for controls in (False, True):
            Path('m9.pof').write_bytes(pof(part, design(part, controls)))
            yield part, vectors(part, controls)


def check(tool):
    def run(data, *args, error=None):
        Path('m9.pof').write_bytes(data)
        p = subprocess.run([tool, '--equations', '--format=graph-json', *args, 'm9.pof'],
                           text=True, capture_output=True, timeout=10)
        if error:
            assert p.returncode == 2 and error in p.stderr and not p.stdout, (part, p.stderr)
            return
        assert not p.returncode, (part, p.stderr)
        return json.loads(p.stdout)

    for part in PARTS:
        b = design(part)
        image = pof(part, b)
        g = run(image, '--strict')
        assert g == run(image, '-d', part) and g['device'] == part
        assert len(g['storage']) == 4
        assert {p['pin'] for p in g['ports']} == set(pins(part).values())
        if part[-5:] in BALLS:
            labels = {p['pin']: p['ball'] for p in g['ports']}
            assert [labels[i] for i in pins(part).values()] == BALLS[part[-5:]].split()
        run(image[:-1], error='POF')
        run(pof(part, b, 1), error='security')
        run(image, '-d', 'epm9320rc208' if part.endswith('84') else 'epm9320lc84', error='mismatch')
        for pos, msg in [(201541, 'switch'), (190080+130, 'switch'), (182400, 'mode'),
                         (190081, 'interconnect'), (194040, 'switch')]:
            b[pos] ^= 1
            run(pof(part, b), error=msg)
            b[pos] ^= 1
        if part.startswith('epm9320a'):
            b[-1] = 0
            run(pof(part, b), error='user code')


if __name__ == '__main__':
    tool = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        previous = os.getcwd()
        try:
            os.chdir(tmp)
            check(tool)
        finally:
            os.chdir(previous)
