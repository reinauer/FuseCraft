#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""jed2svf writes SVF files that program an EPM7032S, EPM7064S or EPM7128S
from its POF, and plays them back into the POF bits.

For each density a POF with random product terms, cell settings, PIA
selections and pad bits (the device bits at the values every published
file has, but for device bit 1, which MAX+PLUS II sets for the inverted
GCLK1, and the user code) is turned into an SVF file; jed2svf plays every file it writes
through its model of the device, and --to-jed plays it again into a fuse
map that must hold the bits of the POF; with -d naming the package it
writes a POF again, with the same programming data; jedsim gives the
same equations for a working design and for its POF played back.
A file that only verifies gives the same bits. The file has the sequence of the published files: the
silicon ID check at the address with bits 107 and n-1 set, the bulk erase,
one program pulse per row (107 + 4w + 4 rows) and the verify.

A POF with the security bit, with a device bit whose place is not known,
and
the modes the published files do not show (blank check, a program without
the erase, the read protection, XSVF) are refused.

Usage: jed2svf_max7.py <bindir>
"""
import random
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

# cells, POF bits, PIA selector width, pads, order code
DEVICES = {32: (15033, 4, 32, 'EPM7032SLC44-10'), 64: (30609, 8, 64, 'EPM7064STC100-10'),
           128: (62703, 13, 96, 'EPM7128SLC84-15')}


def crc(data):
    c = 0xffff
    for byte in data:
        x = (byte ^ c) & 255
        x ^= (x << 4) & 255
        c = (c >> 8) ^ (x << 8) ^ (x << 3) ^ (x >> 4)
    return c ^ 0xffff


def packet(tag, body):
    return struct.pack('<HI', tag, len(body)) + body


def pof(name, bits, security=0):
    data = b'POF\0' + struct.pack('<II', 65536, 6)
    data += packet(1, b'test\0') + packet(2, (name + '\0').encode())
    data += packet(3, b'test\0') + packet(5, struct.pack('<H', security))
    raw = bytearray((len(bits) + 7) // 8)
    for i, b in enumerate(bits):
        raw[i >> 3] |= b << (i & 7)
    data += packet(17, struct.pack('<IHIH', 0, len(bits) >> 16, len(bits), 1) + bytes(raw))
    data += struct.pack('<HI', 8, 2)
    return data + struct.pack('<H', crc(data))


def layout(cells):
    nbits, w, pads, _ = DEVICES[cells]
    step = w + (cells >= 128)
    pia = 453 * cells
    oe = pia + cells // 16 * 36 * step
    first_pad = nbits - 27 - 6 * pads
    return nbits, w, oe, first_pad


def design(cells, seed):
    nbits, w, oe, first_pad = layout(cells)
    rnd = random.Random(seed)
    bits = [1] * nbits
    bits[nbits - 27] = 0                    # device bit 0
    bits[nbits - 26] = rnd.getrandbits(1)   # device bit 1: GCLK2, or GCLK1 inverted
    for i in range(nbits - 16, nbits):      # device bits 11-26: the user code
        bits[i] = rnd.getrandbits(1)
    for i in range(oe):                     # terms, cell settings, PIA
        bits[i] = rnd.getrandbits(1)
    for i in range(oe, first_pad):          # the global enables
        bits[i] = rnd.getrandbits(1)
    for i in range(first_pad, nbits - 27):  # pads
        bits[i] = rnd.getrandbits(1)
    return bits


def packets(path):
    data = Path(path).read_bytes()
    assert data[:4] == b'POF\0'
    off, out = 12, {}
    while off + 6 <= len(data):
        tag, n = struct.unpack_from('<HI', data, off)
        out[tag] = data[off + 6:off + 6 + n]
        off += 6 + n
    return out


def run(bindir, *args, code=0):
    p = subprocess.run([str(Path(bindir) / 'jed2svf'), *map(str, args)], capture_output=True, text=True)
    assert code is None or p.returncode == code, (args, p.returncode, p.stdout, p.stderr)
    return p.stdout + p.stderr


def jed_bits(path, n):
    text = Path(path).read_text()
    f = ['0'] * n
    for a, v in re.findall(r'L(\d+) ([01]+)', text):
        a = int(a)
        f[a:a + len(v)] = list(v)
    return [int(c) for c in f]


def main():
    bindir = Path(sys.argv[1]).resolve()
    checks = 0
    with tempfile.TemporaryDirectory(prefix='jed2svf-max7-') as tmp:
        tmp = Path(tmp)
        for cells, (nbits, w, pads, name) in DEVICES.items():
            bits = design(cells, cells)
            bits[nbits - 26] = 1                # the second clock is GCLK1 inverted
            src = tmp / f'd{cells}.pof'
            src.write_bytes(pof(name, bits))
            svf = tmp / f'd{cells}.svf'
            run(bindir, '-o', svf, src)
            back = tmp / f'd{cells}.jed'
            run(bindir, '--to-jed', '-o', back, svf)
            assert jed_bits(back, nbits) == bits, cells
            checks += 1
            ver = tmp / f'v{cells}.svf'
            run(bindir, '--mode', 'verify', '-o', ver, src)
            run(bindir, '--to-jed', '-o', back, ver)
            assert jed_bits(back, nbits) == bits, cells
            checks += 1
            run(bindir, '--mode', 'erase', '-o', tmp / f'e{cells}.svf', src)
            checks += 1
            # back into a POF of the part, which jedsim reads
            again = tmp / f'a{cells}.pof'
            out = run(bindir, '--to-jed', '-o', again, svf, code=2)
            assert 'package' in out, out
            run(bindir, '--to-jed', '-d', name, '-o', again, svf)
            assert packets(again)[17] == packets(src)[17], cells
            assert packets(again)[2] == (name + '\0').encode()
            checks += 1

            trace = run(bindir, '--trace', svf).splitlines()
            rows = 107 + 4 * w + 4
            alen = rows + 110
            sirs = [l.split()[-1] for l in trace if l.startswith('SIR')]
            assert sirs[0] == '071' and sirs[-2:] == ['079', '03e'], sirs[:3]
            assert sirs.count('00a') == rows + 1, (sirs.count('00a'), rows)
            ident = 1 << 107 | 1 << (alen - 1)
            sdrs = [l for l in trace if l.startswith('SDR')]
            assert sdrs[0] == 'SDR %d TDI %0*x' % (alen, (alen + 3) // 4, ident), sdrs[0]
            row0 = 1 << 106 | 1 << (alen - 2)
            assert 'SDR %d TDI %0*x' % (alen, (alen + 3) // 4, row0) in sdrs
            assert 'RUNTEST DRPAUSE 50 TCK ENDSTATE DRPAUSE' in trace
            checks += 1
        # a working EPM7032S design goes through the file and back to a
        # POF with the same equations
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        import jedsim_max7000
        src = tmp / 'w.pof'
        src.write_bytes(jedsim_max7000.pof('7032S', 'LC44', jedsim_max7000.design('7032S', 'LC44')))
        run(bindir, '-o', tmp / 'w.svf', src)
        run(bindir, '--to-jed', '-d', 'EPM7032SLC44-10', '-o', tmp / 'w2.pof', tmp / 'w.svf')
        eqs = []
        for f in (src, tmp / 'w2.pof'):
            p = subprocess.run([str(bindir / 'jedsim'), '--equations', str(f)], capture_output=True, text=True,
                               stdin=subprocess.DEVNULL)
            assert p.returncode == 0 and 'Device' in p.stdout, p.stderr
            eqs.append(p.stdout)
        assert eqs[0] == eqs[1]
        checks += 1
        # the silicon ID of the EPM7032S reads "ALTE" "RA"
        assert re.search(r'SDR 16 TDI ffff TDO 414c', run(bindir, '--trace', tmp / 'd32.svf'))
        checks += 1

        refusals = [
            (pof(DEVICES[32][3], design(32, 2), security=1), [], 'security bit'),
            (pof(DEVICES[32][3], design(32, 3)[:-27] + [0] * 27), [], 'device bit'),
            (pof(DEVICES[32][3], design(32, 4)), ['--mode', 'blank'], 'erased'),
            (pof(DEVICES[32][3], design(32, 4)), ['--no-erase'], 'bulk erase'),
            (pof(DEVICES[32][3], design(32, 4)), ['--protect'], 'security bit'),
            (pof(DEVICES[32][3], design(32, 4)), ['--format', 'xsvf'], 'XSVF'),
        ]
        for k, (data, args, words) in enumerate(refusals):
            src = tmp / f'r{k}.pof'
            src.write_bytes(data)
            out = run(bindir, *args, '-o', tmp / f'r{k}.out', src, code=2)
            assert words in out, (k, out)
            checks += 1
    print(f'PASS: {checks} jed2svf MAX 7000S checks')
    return 0


if __name__ == '__main__':
    sys.exit(main())
