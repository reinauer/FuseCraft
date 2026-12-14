# SPDX-License-Identifier: BSD-2-Clause
"""Synthetic XC7336 words, in MAKEJED and Intel HEX formats."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def words():
    for row in range(96):
        if row % 2 == 0:
            columns = [8*k+i for k in range(3, 8) for i in range(5)]
        else:
            columns = [8*k+i for k in range(3) for i in range(5)] + [24, 26, 27, 28, 29]
            if row <= 15 or 23 <= row <= 47:
                columns += list(range(33 if 3 <= row <= 15 else 32, 37))
                columns += list(range(40, 41 if row == 23 else 44))
        for col in columns:
            yield 64*row + col
    for base in range(128, 256, 16):
        offsets = range(2 if base == 144 else 0, 9) if base < 192 else [0,1,2,3,4,5,9,10,11]
        for i in offsets:
            yield from range((base+i)*64+32, (base+i)*64+56)


def record(a, data, kind=0):
    seq = bytes([len(data), a >> 8, a & 255, kind]) + data
    return ':' + (seq + bytes([-sum(seq) & 255])).hex().upper() + '\r\n'


def fixture():
    program = {a: (a ^ (a >> 8)) & 255 for a in words()}
    assert len(program) == 4019
    fields = ['\x02\r\nXC7336-5PC44\r\nTEST*', 'QF128960*', 'F1*']
    raw = [record(65535, b'\x0e'), record(65534, b'\x04'), record(0, b'\0\0', 2)]
    for a, v in program.items():
        fields.append(f'L{a:05d} ' + f'{v:08b}'[::-1] + '*')
        raw.append(record(a, bytes([v])))
    fields.append('C%04X*\r\n\x03' % ((sum(program.values()) - 0x4773) & 65535))
    raw.append(record(0, b'', 1))
    return '\r\n'.join(fields).encode(), ''.join(raw).encode()


def check(folder, exe):
    a = folder / 'image.jed'
    b = folder / 'image.prg'

    def run(*args, part='xc7336pc44', expected=0):
        r = subprocess.run([exe, '--json', '--xepld', part, *args],
                           capture_output=True, timeout=15)
        assert r.returncode == expected, (args, r.stderr, r.stdout[:300])
        if not expected:
            return json.loads(r.stdout)

    jed, raw = fixture()
    a.write_bytes(jed)
    b.write_bytes(raw)
    data = run('--fuses', '0:8', '--diff', b, a)
    assert data['range']['bits'] == '00011000'
    assert data['fuses'] == 32152 and data['xepld_qf'] == 128960
    run(a, part='XC7318PC44', expected=2)
    run(b, part='XC7354PC44', expected=2)
    run(a, part='XC7336', expected=2)
    run(a, part='XC73108PQ100', expected=2)
    for bad in (jed[:-1], jed.replace(b'QF128960', b'QF128961'),
                jed.replace(b'L00024 ', b'L00025 '), jed.replace(b'00011000*', b'00011001*', 1),
                jed.replace(b'L00024 ', b'L65536 '), jed + b'0001', jed + b'\x00'):
        a.write_bytes(bad)
        run(a, expected=2)
    a.write_bytes(jed)
    for bad in (raw[:-13], raw.replace(b'0EF3', b'0EF2', 1),
                raw.replace(b':01FFFF', b':01FFFE', 1),
                raw.replace(record(24, b'\x18').encode(), b''),
                raw.replace(record(24, b'\x18').encode(), record(25, b'\x18').encode()),
                raw.replace(record(0, b'\0\0', 2).encode(), record(0, b'\x10\0', 2).encode())):
        b.write_bytes(bad)
        run(b, expected=2)
    b.write_bytes(raw.replace(record(24, b'\x18').encode(), record(24, b'\x19').encode()))
    run('--diff', b, a, expected=1)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(tmp), Path(sys.argv[1]).resolve())
