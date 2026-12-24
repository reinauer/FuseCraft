# SPDX-License-Identifier: BSD-2-Clause
"""Construct a minimal EP610 image independently in both containers."""
import json
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile



def crc(data):
    # X25, written as a byte recurrence.
    c = 0xffff
    for byte in data:
        x = (byte ^ c) & 255
        x ^= (x << 4) & 255
        c = (c >> 8) ^ (x << 8) ^ (x << 3) ^ (x >> 4)
    return c ^ 0xffff


def packet(tag, body):
    return struct.pack('<HI', tag, len(body)) + body


def image():
    # The first cell samples pin 2 on the dedicated clock at pin 13.
    data = b'POF\0' + struct.pack('<II', 65536, 7)
    data += packet(1, b'FuseCraft\0') + packet(2, b'EP610\0') + packet(5, b'\0\0')
    matrix = bytearray(400)
    matrix[:40] = matrix[360:] = bytes([1])*40
    matrix[1] = 0
    data += packet(7, struct.pack('<6H', 0, 0, 10, 40, 255, 0) + matrix)
    data += packet(7, struct.pack('<6H', 0, 64, 10, 40, 255, 0) + bytes(400))
    data += packet(6, struct.pack('<IHHB', 6400, 82, 1, 25) + bytes(10))
    data += struct.pack('<HI', 8, 2)
    return data + struct.pack('<H', crc(data))


def run(*args, expected=0):
    result = subprocess.run([BIN / args[0], *args[1:]], capture_output=True, text=True, timeout=30)
    assert result.returncode == expected, (args, result.stderr, result.stdout[:200])
    if expected:
        assert not result.stdout and result.stderr
    return result.stdout


def test():
    data = image()
    Path('test.pof').write_bytes(data)
    Path('test.jed').write_bytes(('\x02Example*ND EP610*QF6482*QP24*F0*L0 10' +
                                  '1'*38 + '*L360 ' + '1'*40 + '*L6400 10011*\x030000').encode())
    args = ('jedsim', '--equations', '--no-names')
    for fmt in ['graph-json', 'json', 'text', 'cupl', 'verilog', 'vhdl']:
        flags = (*args, '--format=' + fmt)
        assert run(*flags, 'test.jed') == run(*flags, 'test.pof'), fmt
    assert run('jed2pld', '-s', '-o', '-', 'test.pof') == run(*args, '--pld', 'test.pof')
    cmd = 'set P2=1;step;set P13=1;step;set P2=0;step;set P13=0;step;set P13=1;step'
    out = run('jedsim', '-e', cmd, 'test.pof')
    assert ''.join(line.split('P22=')[1][0] for line in out.splitlines()) == 'LHHHL', out
    toggle = Path('test.jed').read_bytes().replace(b'L6400 10011', b'L6400 10111')
    Path('toggle.jed').write_bytes(toggle)
    cmd = 'set P2=1;step;set P13=1;step;set P13=0;step;set P13=1;step'
    out = run('jedsim', '-e', cmd, 'toggle.jed')
    assert ''.join(line.split('P22=')[1][0] for line in out.splitlines()) == 'LHHL', out
    for name in ('ep610dump', 'ep610dip40', 'ep610j28', 'ep610pc-', 'ep610iXYZ'):
        run(*args, '-d', name, 'test.pof', expected=2)
    for name in ('EP610DC-25', 'EP610IPC-30', 'EP600IDM883B-70', 'ep610dip24'):
        assert run(*args, '-d', name, 'test.pof') == run(*args, 'test.pof')
    run(*args, '-d', 'ep910', 'test.pof', expected=2)
    run(*args, '-d', 'ep1810gc-35', 'test.jed', expected=2)
    bad = data.replace(struct.pack('<6H', 0, 64, 10, 40, 255, 0),
                       struct.pack('<6H', 0, 64, 10, 39, 255, 0))
    for blob in [data[:-1], data + b'x', data[:14] + bytes([255])*4 + data[18:],
                 data[:-1]+bytes([data[-1] ^ 1]), bad[:-2]+struct.pack('<H', crc(bad[:-2]))]:
        Path('bad.pof').write_bytes(blob)
        run(*args, 'bad.pof', expected=2)
    # Compile a real design for each existing catalog package, then
    # exercise the pin levels independently from the equation printer.
    for part, pin, out in [('ep600', 2, 22), ('ep600lcc', 3, 26),
                           ('ep900', 2, 36), ('ep900lcc', 3, 40), ('ep1800', 50, 2)]:
        Path('source.pld').write_text(f'Name source; Device {part}; Pin {pin}=x; Pin {out}=y; y=x;\n')
        run('cupl', '-jxm1', '-u', str(BIN.parent/'share/fusecraft/fusecraft.dl'), 'source.pld')
        graph = json.loads(run(*args, '--format=graph-json', 'source.jed'))
        assert graph['device'] == part
        result = run('jedsim', '--no-names', '-e', f'step;set P{pin}=1;step', 'source.jed')
        assert f'P{out}=L' in result.splitlines()[0] and f'P{out}=H' in result.splitlines()[1], result


if __name__ == '__main__':
    BIN = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        previous = os.getcwd()
        try:
            os.chdir(tmp)
            test()
        finally:
            os.chdir(previous)
