# SPDX-License-Identifier: BSD-2-Clause
"""Construct tag-7 POFs with independent outputs in multiple LABs."""
from pathlib import Path
import json
import struct
import subprocess
import sys
import tempfile

from jedsim_classic import crc, packet

PARTS = ('5064j 5064l 5128g 5128j 5128l 5128al 5130g 5130j 5130l 5130q 5130w '
         '5192g 5192j 5192l').split()


def geometry(part):
    if part.startswith('5064'):
        return 4, [9, 11, 12, 13], [37, 8, 15, 30]
    if part.startswith('5128'):
        return 8, [32, 34, 35, 36], [4, 31, 38, 65]
    if part.startswith('5192'):
        return 12, [41, 42, 43, 44], [4, 38, 46, 80]
    if part[-1] in 'jl':
        return 8, [36, 37, 38, 41], [8, 21, 22, 35]
    return 8, [59, 60, 61, 64], [23, 40, 41, 58]


def matrices(part):
    n = geometry(part)[0]
    full = (1 << n)-1
    large = part.startswith('5130')
    slices = [32, 40, 32, 48] if large else [48, 32, 48]
    for block in range(16):
        oe = block in (0, 1, 4, 5, 10, 11, 14, 15)
        if large and part[-1] in 'jl' and block in (1, 4):
            oe = False
        for j, height in enumerate(slices):
            yield 16*block, 64*j, 9+int(large and oe), height, full
        if oe and not large:
            mask = full
            if n == 4 and block in (10, 11):
                mask = 5
            if n == 8 and block < 5:
                mask = 0x99
            if n == 12 and block < 10:
                mask = 0x861
            for j, height in enumerate(slices):
                yield 16*block+9, 64*j, 1, height, mask
    for j, height in enumerate(slices):
        yield 322, 64*j, 1, height, full
    for x in (448, 464, 480):
        if n == 4:
            for y in (256, 448):
                yield x, y, 8, 46, full
        else:
            middle = 48 if large else 42 if n == 8 else 40
            for i, height in enumerate([48]+[middle]*(n//2-2)+[48]):
                yield x, 256+64*i, 8, height, full


def design(part, register=False, all_pads=False, extra=None):
    n, _, _ = geometry(part)
    base = 64 if part.startswith('5130') else 32
    programs = {}
    for x, y, cols, rows, mask in matrices(part):
        if x >= 256 or y or x % 16+cols != 10:
            continue
        if x//16 and not all_pads:
            continue
        for bit in range(n):
            if mask & (1 << bit):
                if not all_pads and len(programs) == 4:
                    break
                k = len(programs) % 4
                # (a & !b | c) XOR d, rotating the inputs at each pad.
                terms = [[base+2*((k+3) % 4)+1],
                         [base+2*k+1, base+2*((k+1) % 4)], [base+2*((k+2) % 4)+1],
                         None, [], None, None]
                if register:
                    terms[4:7] = [[base+1], [], []]
                programs[(x//16, bit)] = terms
    name = 'EPM'+part.upper()+'C'+('-12' if part == '5128al' else '')
    packets = [packet(1, b'probe\0'), packet(2, name.encode()+b'\0'),
               packet(3, b'\0'), packet(5, b'\0\0')]
    for x, y, cols, rows, mask in matrices(part):
        payload = bytearray(struct.pack('<6H', x, y, cols, rows, mask, n == 12))
        for i in range(x, x+cols):
            block, slot = divmod(i, 16)
            for j in range(y, y+rows):
                word = (1 << n)-1
                if slot < 7 and block < 16:
                    for k in range(n):
                        terms = programs.get((block, k))
                        if terms and (terms[slot] is None or j in terms[slot]):
                            word ^= 1 << k
                if (i, j) == extra:
                    word ^= 1
                payload.extend(word.to_bytes(1+(n == 12), 'little'))
        packets.append(packet(7, payload))
    data = (b'POF\0'+struct.pack('<II', 65536, len(packets)+1)+b''.join(packets)
            +struct.pack('<HI', 8, 2))
    return data+struct.pack('<H', crc(data))


def vectors(part):
    _, ins, outs = geometry(part)
    steps = [f'{i:04b}' for i in range(16)]
    expected = []
    for step in steps:
        v = list(map(int, step))*2
        expected.append(''.join('LH'[bool((v[i] and not v[i+1]) or v[i+2]) ^
                                     bool(v[i+3])] for i in range(4)))
    return dict(pins=dict(zip('abcdwxyz', ins+outs)), inputs=list('abcd'), outputs=list('wxyz'),
                steps=steps, expect=expected, bidir=[])


def images():
    for part in PARTS:
        Path('lab.pof').write_bytes(design(part))
        yield 'epm'+part, vectors(part)


def check(tool, path):
    def read(data, *args, fail=False):
        path.write_bytes(data)
        r = subprocess.run([tool, '--equations', '--format=graph-json', *args, path],
                           capture_output=True, timeout=20)
        if fail:
            assert r.returncode == 2 and not r.stdout, (part, r.stderr)
        else:
            assert not r.returncode, (part, r.stderr)
            return json.loads(r.stdout)

    for part in PARTS:
        image = design(part)
        g = read(image, '--strict')
        assert g == read(image, '-d', 'epm'+part)
        assert not g['storage'] and g['device'] == 'epm'+part
        assert {p['pin'] for p in g['ports']} == set(vectors(part)['pins'].values()), part
        assert all(bool(p['ball']) == part.endswith('g') for p in g['ports'])
        assert len(read(design(part, register=True))['storage']) == 4
        read(image, '-d', 'epm5032l', fail=True)
        read(image[:-1], fail=True)
        read(image[:-1]+bytes([image[-1] ^ 1]), fail=True)
        for pos in [(1, 0), (448, 256), (322, 0), (7, 0)]:
            read(design(part, extra=pos), fail=True)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(sys.argv[1]).resolve(), Path(tmp)/'test.pof')
