# SPDX-License-Identifier: BSD-2-Clause
"""Check single-stream POF geometry and CRC independently of logic decoding."""
from pathlib import Path
import json
import struct
import subprocess
import sys
import tempfile


def packet(tag, data):
    return struct.pack('<HI', tag, len(data)) + data


def image(name='EPM7032SLC44-7', n=15033, selector=0, flag=0, tail=1, title=b'probe\0',
          count=None, prefix=0, duplicate=False):
    stream = struct.pack('<IHIH', prefix, selector, n if count is None else count, 1)
    stream += bytes([0x86]) + bytes((n+7)//8-2) + bytes([tail])
    parts = [packet(1, b'test\0'), packet(2, name.encode()+b'\0'), packet(3, title),
             packet(5, struct.pack('<H', flag)), packet(17, stream)]
    if duplicate:
        parts[2] = parts[1]
    data = b'POF\0' + struct.pack('<II', 65536, 6) + b''.join(parts) + struct.pack('<HI', 8, 2)
    crc = 65535
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0x8408 if crc & 1 else 0)
    return data + struct.pack('<H', crc ^ 65535)


def check(folder):
    left, right = folder/'left.pof', folder/'right.pof'

    def run(data, *args, expected=0):
        left.write_bytes(data)
        p = subprocess.run([sys.argv[1], '--pof', '--json', *args, left], timeout=10,
                           text=True, capture_output=True)
        assert p.returncode == expected, (args, p.stderr, p.stdout[:200])
        if expected == 2:
            assert not p.stdout
            return
        result = json.loads(p.stdout)
        assert int(result['pof_crc'], 16) == int.from_bytes(data[-2:], 'little')
        return result

    for part, n, pins in [('EPM7032SLC44', 15033, 44), ('EPM7032STC44', 15033, 44),
                          ('EPM7064SLC44', 30609, 44), ('EPM7128SLC84', 62703, 84),
                          ('EPM7128STC100', 62703, 100), ('EPM7160SLC84', 78963, 84),
                          ('EPM7256SQC208', 131505, 208), ('EPM9320LC84', 201551, 84)]:
        r = run(image(part, n, n >> 16), '--fuses', '0:9')
        assert r['range']['bits'] == '011000010' and r['ones'] == 4
        assert r['design'] == part and r['fuses'] == n and r['pins'] == pins
        assert r['pof_security'] == 0 and r['checksum'] == '0087'
    right.write_bytes(image(tail=255, flag=1))
    cmp = run(image(), '--diff', right)['comparison']
    assert cmp['count'] == 0 and cmp['pof_security'] == 1
    cmp = run(image(tail=0), '--diff', right, expected=1)['comparison']
    assert cmp['differences'] == [dict(fuse=15032, left=0, right=1)]
    good = image()
    for bad in [good[:-1], good+b'!', good[:80]+bytes([good[80]^1])+good[81:],
                good[:14]+b'\xff'*4+good[18:], image(prefix=1), image(selector=3),
                image('EPM7256SQC208', 131505, 1),
                image(name='EPM7032LC44'), image(name='EPM7032SLC44-7x'), image(flag=2),
                image(title=b'a\0b\0'), image(duplicate=True), image(count=15034),
                image(n=15041, count=15033), image(n=15025), bytes(65536)]:
        run(bad, expected=2)
    for args in [('--config',), ('--xepld', 'XC7336PC44'), ('--fuses', '15033:1'),
                 ('--pof',), ('--diff', right)]:
        right.write_bytes(good[:-1])
        run(good, *args, expected=2)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(tmp))
