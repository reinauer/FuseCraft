# SPDX-License-Identifier: BSD-2-Clause
"""Build ispLSI 1000 register maps directly in JEDEC scan order."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

# Device ordering code, package positions for D, clock, reset and Q.
CASES = {
    '1016-60LJ44': (32, 11, 35, 15), '1016-60LH44/883': (32, 11, 35, 15),
    '1016-60LT44': (26, 5, 29, 9),
    '1024-60LJ68': (40, 16, 20, 22), '1024-60LH68/883': (40, 16, 20, 22),
    '1024-60LT100': (45, 9, 17, 19),
    '1032-60LJ84': (41, 20, 24, 26), '1032-60LG84/883': (41, 20, 24, 26),
    '1032-60LT100': (36, 11, 15, 17),
    '1048-50LQ120': (35, 14, 18, 20),
    '1048C-50LQ128': (37, 15, 19, 21), '1048C-50LG133/883': (37, 15, 19, 21),
    '1016E-80LJ44': (32, 11, 35, 15), '1016E-80LT44': (26, 5, 29, 9),
    '1032E-70LJ84': (60, 20, 24, 26), '1032E-70LT100': (59, 11, 15, 17),
    '1048E-50LQ128': (77, 15, 19, 21), '1048E-50LT128': (77, 15, 19, 21),
}


def register(part, all_pads=False):
    n = int(part[2:4])
    enhanced = 'E' in part
    width = 10*n
    rows = {16: 96, 24: 102, 32: 108, 48: 120}[n]
    if enhanced:
        rows = {16: 110, 32: 134, 48: 158}[n]
    if 'C' in part:
        rows = 156
    bits = bytearray(b'1' * (rows * width))

    def clear(row, col):
        start = row*width + (width//2 if col % 2 else 0)
        bits[start + (width-1-col)//2] = 48

    if not enhanced and 'C' not in part and n != 32:
        clear(0, 9 if n == 16 else 49)
    for block in range(n):
        top = block < n//2
        pos = 20*(block if top else n-1-block)

        def link(row, col):
            clear(row if top else rows-1-row, pos+col)

        if enhanced:
            for x in (0, 10):
                for off in (2, 5, 6, 8):
                    link(0, x+off)
            link(3, 11)
        else:
            for x in (3, 4, 13, 14, 16):
                link(0, x)
            for x in (3, 5, 9, 10, 17):
                link(2, x)
            for x in (1, 18):
                link(1, x)
            if n == 32:
                link(2, 6)
                link(2, 12)
            if 'C' in part:
                link(1, 0)
                link(1, 19)
            link(3, 4)
            link(3, 5)
        for io in (2*block, 2*block+1):
            if not all_pads and io:
                continue
            side = io % 2 if top else 1 - io % 2
            if enhanced:
                link(1, 10*side+8)
                link(2, 10*side+1+block%8)
            else:
                link(0, 18 if side else 1)
                link(1, 17-io%16)
    if not all_pads:
        # A0 uses the first product in its fourth bank and input 15.
        if enhanced:
            for y, x in [(4, 18), (6, 13), (12, 13), (43, 17)]:
                clear(y, x)
        else:
            for y, x in [(3, 17), (5, 15), (10, 15), (42+(24 if 'C' in part else n//4), 17)]:
                clear(y, x)
    return bits


def enable(part, line):
    """Give the A0 pad a product term output enable on the given line."""
    bits = register(part)
    width = 10*int(part[2:4])

    def set_bit(row, col, value):
        start = row*width + (width//2 if col % 2 else 0)
        bits[start + (width-1-col)//2] = value

    if 'E' in part:
        # The E die selects line 6 or 7; product 19 of A6 drives line 7.
        set_bit(1, line, 48)
        for row, col in ((6, 19), (2, 9)):
            set_bit(row, 120+col, 48)
    else:
        # Line 0 comes from the lower half of the megablock. Product 19
        # of A0 reads input 15, which the register map already routes.
        set_bit(0, 2, 48)
        if line:
            set_bit(1, 1, 49)
        for row, col in ((5, 19), (2, 16), (10, 19)):
            set_bit(row, col, 48)
    return bits


def image(part, bits):
    return (f'\x02PART NAME : ispLSI{part}\n*QF{len(bits)}*G0*L0 '.encode()
            + bits + b'*\x030000')


def images():
    for part, pins in CASES.items():
        Path('lsi.jed').write_bytes(image(part, register(part)))
        name = 'isplsi' + (part.split('-')[0] + 'L' + part.split('L')[1]).lower()
        yield name, dict(pins=dict(zip('dcry', pins)), inputs=list('dcr'), outputs=['y'],
                         bidir=[], steps=['000', '101', '111', '001', '000', '101', '111'],
                         expect=list('LLHHLLH'))


def check(tool):
    def graph(data, *args, error=None):
        Path('lsi.jed').write_bytes(data)
        p = subprocess.run([tool, '--equations', '--format=graph-json', *args, 'lsi.jed'],
                           capture_output=True, text=True, timeout=20)
        if error:
            assert p.returncode == 2 and error in p.stderr and not p.stdout, (args, p.stderr)
            return
        assert p.returncode == 0, (args, p.stderr)
        return json.loads(p.stdout)

    listed = subprocess.check_output([tool, '--devices'], text=True)
    found = set()
    for part, (name, meta) in zip(CASES, images()):
        found.add(name)
        data = Path('lsi.jed').read_bytes()
        model = graph(data, '--strict')
        assert model['device'] == name and len(model['storage']) == 1
        assert {p['pin'] for p in model['ports']} == set(meta['pins'].values())
        assert model == graph(data, '-d', name)
        if 'LG' in part:
            expected = {'E1', 'G1', 'L5', 'F1'} if '84' in part else {'G1', 'H1', 'M4', 'J2'}
            assert {p['ball'] for p in model['ports']} == expected
        graph(data.replace(b'G0', b'G1'), error='security')
        graph(data.replace(b'G0', b'QP1'), error='package mismatch')
        graph(data, '-d', 'isplsi1016lj44' if name.endswith('lt44') else 'isplsi1016lt44',
              error='disagree')
    assert found == {r.split()[0] for r in listed.splitlines() if r.startswith('isplsi')}
    part = next(iter(CASES))
    bits = register(part)
    bits[46*160+151] = 49
    graph(image(part, bits), error='unrouted')
    bits = register(part)
    bits[48*160+151] = 48
    graph(image(part, bits), error='multiple')
    bits = register(part)
    bits[160+151] = 49
    graph(image(part, bits), error='route and enable')
    graph(image(part, bits[:-1]), error='fuse count')
    graph(image('1016-60XX44', bits), error='unknown ispLSI')

    def text(part, bits):
        Path('lsi.jed').write_bytes(image(part, bits))
        return subprocess.check_output([tool, '--equations', 'lsi.jed'], text=True, timeout=20)

    # The last switch bank of the E die reads the second half of the pads.
    bits = register('1016E-80LJ44')
    for row, value in ((43, 49), (63, 48)):
        start = row*160 + 80
        bits[start + (159-17)//2] = value
    model = graph(image('1016E-80LJ44', bits))
    assert {p['pin'] for p in model['ports'] if p['read']} == {10, 11, 35}

    # The programmed polarity fuse inverts a product term enable.
    assert '!P15.oe  =>\n    P32\n' in text(part, enable(part, 0))
    assert '!P15.oe  =>\n    1\n' in text('1016E-80LJ44', enable('1016E-80LJ44', 7))
    graph(image(part, enable(part, 1)), error='missing ispLSI output enable product')
    # The C and E dies can use a global enable pin instead.
    assert '!P15.oe  =>\n    P2\n' in text('1016E-80LJ44', enable('1016E-80LJ44', 0))
    bits = register('1048C-50LQ128')
    bits[(479-2)//2] = 48
    assert '!P21.oe  =>\n    P64\n' in text('1048C-50LQ128', bits)
    model = graph(image('1048C-50LG133/883', bits))
    assert {p['ball'] for p in model['ports'] if p['read']} == {'G1', 'H1', 'M4', 'N13'}
    graph(image('1016E-80LJ44', enable('1016E-80LJ44', 5)), error='E output enable')


if __name__ == '__main__':
    executable = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        prev = os.getcwd()
        try:
            os.chdir(tmp)
            check(executable)
        finally:
            os.chdir(prev)
