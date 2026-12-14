# SPDX-License-Identifier: BSD-2-Clause
"""Single-array MAX 5000. Build one registered pad from an expander."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
from jedsim_classic import crc, packet


def blank(n):
    return list('1'*(10*n*(4*n+16)) + ('1'*10+'00'+'1'*8)*n + '0000')


def set_row(b, n, i, t, column):
    width = 4*n+16
    pos = (10*i+t)*width
    b[pos:pos+width] = '0'*width if column == 'low' else '1'*width
    if isinstance(column, int):
        b[pos+column] = '0'


def design(n):
    bits = blank(n)
    # Use the expander from the buried partner. Row 1 inverts its
    # active-low result through the XOR. The next input enables the pad.
    set_row(bits, n, 0, 7, 4*n)
    for t, value in enumerate([2, 'high', 'low', 'low', 'high', 'high', 'low']):
        set_row(bits, n, 1, t, value)
    set_row(bits, n, 1, 9, 4*n+2)
    return bits


def jedec(part, bits):
    image = ''.join(bits)
    total = sum(int(image[i:i+8][::-1], 2) for i in range(0, len(bits), 8)) & 65535
    frame = f'\x02test*ND {part}*QF{len(bits)}*L0 {image}*C{total:04X}*\x03'.encode()
    return frame + b'%04X' % (sum(frame) & 65535)


def pof(n, part, bits):
    # Assemble each byte by reading the same logical position from
    # four or eight consecutive logic-cell records.
    width = 4*n+16
    lanes = n//4
    body = b'POF\0' + struct.pack('<II', 65536, 11)
    body += packet(1, b'fixture\0') + packet(2, part.encode()+b'\0') + packet(5, b'\0\0')
    for base, height, first in [(0, 4*n, 0), (160, 8, 4*n), (173, 1, 0),
                                (176, 8, 4*n+8), (189, 1, 1)]:
        data = bytearray()
        for col in range(40):
            t, quadrant = divmod(col, 4)
            for y in range(height):
                byte = 0
                for k in range(lanes):
                    cell = quadrant*lanes+k
                    index = (10*cell+t)*width+first+y
                    if height == 1:
                        index = 10*n*width+20*cell+2*t+first
                    byte |= int(bits[index]) << k
                data.append(byte)
        body += packet(7, struct.pack('<6H', 0, base, 40, height, (1<<lanes)-1, 0) + data)
    clk = int(''.join(bits[-4:][::-1]), 2) | (0xf0 if n == 32 else 0)
    body += packet(7, struct.pack('<6HB', 40, 255, 1, 1, 15, 0, clk))
    body += packet(7, struct.pack('<6HB', 255, 254, 1, 1, 255, 0, 255))
    body += struct.pack('<HI', 8, 2)
    return body + struct.pack('<H', crc(body))


def images():
    for n in (16, 32):
        for pkg in ('DLPS' if n == 16 else 'DJLPS'):
            part = f'EPM50{n}{pkg}C'
            bits = design(n)
            Path('max.jed').write_bytes(jedec(part, bits))
            Path('max.pof').write_bytes(pof(n, part, bits))
            pins = ((4, 7, 5, 8) if n == 16 else (6, 9, 7, 10)) if pkg in 'LJ' else (
                (19, 2, 20, 3) if n == 16 else (27, 2, 28, 3))
            yield part, dict(pins=dict(zip('dcey', pins)), inputs=list('dce'), outputs=['y'],
                             bidir=[], steps=['000', '001', '101', '111', '010', '001', '011'],
                             expect=list('ZLLHZHL'))


def check(tool):
    def run(*args, error=False):
        p = subprocess.run([tool, *args], capture_output=True, text=True)
        assert p.returncode == (2 if error else 0), (args, p.stderr[:300])
        return p.stdout

    def graph(file, *args, **kwargs):
        return run('--equations', '--strict', '--format=graph-json', file, *args, **kwargs)

    for part, m in images():
        assert graph('max.jed') == graph('max.pof') == graph('max.pof', '-d', part+'-20')
        assert json.loads(graph('max.jed'))['device'] == part[:-1].lower()
        d, c, e, y = m['pins'].values()
        cmd = ';'.join(f'set {d}={x} {c}={k} {e}={z};step' for x, k, z in m['steps'])
        for f in ('max.jed', 'max.pof'):
            result = run('-e', cmd, f)
            assert [s.split(f'P{y}=')[1][0] for s in result.splitlines()] == m['expect'], result
            formats = run('--formats', f)
            for fmt in ('opal', 'verilog', 'vhdl', 'abel --profile=portable',
                        'ahdl --profile=portable', 'cupl --profile=portable'):
                assert fmt+'\tyes' in formats, formats
    graph('max.pof', '-d', 'epm5016d', error=True)
    data = Path('max.pof').read_bytes()
    Path('max.pof').write_bytes(data[:-1]+bytes([data[-1]^1]))
    graph('max.pof', error=True)
    for pos in (-1, -7):
        bits = design(16)
        bits[pos] = str(1-int(bits[pos]))
        Path('max.jed').write_bytes(jedec('EPM5016DC', bits))
        graph('max.jed', error=True)
    bits = design(16)
    for t in (4, 5):
        set_row(bits, 16, 1, t, 'low')
    set_row(bits, 16, 1, 6, 68)
    Path('max.jed').write_bytes(jedec('EPM5016DC', bits))
    r, = json.loads(graph('max.jed'))['storage']
    assert r['latch'] and r['initial'] == 'X'
    bits = design(16)
    set_row(bits, 16, 1, 4, 70)
    set_row(bits, 16, 1, 5, 72)
    Path('max.jed').write_bytes(jedec('EPM5016DC', bits))
    result = run('-e', 'set 20=1;step;set 9=1;step;set 9=0 1=1;step', 'max.jed')
    assert ''.join(s.split('P3=')[1][0] for s in result.splitlines()) == 'XHL', result


if __name__ == '__main__':
    tool = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        previous = os.getcwd()
        try:
            os.chdir(tmp)
            check(tool)
        finally:
            os.chdir(previous)
