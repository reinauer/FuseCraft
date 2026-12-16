#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""jed2svf writes SVF and XSVF files that program an EPM7032S, EPM7064S or
EPM7128S from its POF, and plays them back into the POF bits.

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

The other modes have the sequences of the Jam files' procedures: the
security bit (--protect, or a POF that sets it) programs the row whose
address has only bit n-109 set with zeros after the verify, next to an
03E; --mode erase clears rows 101 and 102 after the bulk erase; --mode
blank reads every other row in read mode 03A expecting ones; --mode
verify reads in 03A; --no-erase leaves out the bulk erase. Played back,
the security bit comes out as G1 in a fuse map and in the POF's security
field.

Every file is also written as XSVF and decoded here, independently of
jed2svf's reader, into the commands of the SVF file: the same shifts and
expected values, the waits in Pause-DR and Pause-IR as XWAIT.

Refused: a device bit whose place is not known, and --protect with a
mode that does not program.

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


# ------------------------------------------------------------------ #
# SVF and XSVF, read here independently of jed2svf                    #
# ------------------------------------------------------------------ #

def svf_commands(text):
    """The shifts and waits of an SVF file: ('SIR'|'SDR', n, tdi, tdo,
    mask), with tdo and mask None when nothing is compared, and
    ('WAIT', microseconds, run state, end state)."""
    text = re.sub(r'(!|//)[^\n]*', '', text)
    out, last, freq = [], {}, 1e6
    for st in text.split(';'):
        t = st.split()
        if not t:
            continue
        k = t[0].upper()
        if k in ('SIR', 'SDR'):
            n = int(t[1])
            f = {m.group(1).upper(): int(m.group(2), 16)
                 for m in re.finditer(r'(\w+)\s*\(([0-9A-Fa-f\s]*)\)', ' '.join(t[2:]))}
            prev = last.setdefault(k, {})
            if prev.get('n') != n:
                prev.clear()
                prev['n'] = n
            prev.update({key: f[key] for key in ('TDI', 'MASK') if key in f})
            tdo = f.get('TDO')
            mask = prev.get('MASK', (1 << n) - 1) if tdo is not None else None
            if not mask:
                tdo = mask = None
            out.append((k, n, prev.get('TDI', 0), tdo if tdo is None else tdo & mask, mask))
        elif k == 'FREQUENCY':
            freq = float(t[1])
        elif k == 'RUNTEST':
            w = [x.upper() for x in t[1:]]
            us = 0
            for i, x in enumerate(w):
                if x == 'TCK':
                    us = max(us, round(float(w[i - 1]) / freq * 1e6))
                elif x == 'SEC' and (i < 2 or w[i - 2] != 'MAXIMUM'):
                    us = max(us, round(float(w[i - 1]) * 1e6))
            run = w[0] if w[0] in ('IDLE', 'DRPAUSE', 'IRPAUSE') else 'IDLE'
            end = w[w.index('ENDSTATE') + 1] if 'ENDSTATE' in w else run
            out.append(('WAIT', us, run, end))
    return out


XSTATES = ['RESET', 'IDLE', 'DRSELECT', 'DRCAPTURE', 'DRSHIFT', 'DREXIT1', 'DRPAUSE', 'DREXIT2',
           'DRUPDATE', 'IRSELECT', 'IRCAPTURE', 'IRSHIFT', 'IREXIT1', 'IRPAUSE', 'IREXIT2', 'IRUPDATE']


def xsvf_commands(data):
    """The commands of an XSVF file (Xilinx XAPP503) as svf_commands gives
    them: XRUNTEST becomes a wait in Run-Test/Idle after each shift, XWAIT
    a wait in its state."""
    out, pos = [], 0
    size, mask, runtest = 0, None, 0

    def take(n):
        nonlocal pos
        assert pos + n <= len(data), 'XSVF ends inside an instruction'
        pos += n
        return int.from_bytes(data[pos - n:pos], 'big')

    def vec(n):
        return take((n + 7) // 8) & ((1 << n) - 1)

    def shifted():
        if runtest:
            out.append(('WAIT', runtest, 'IDLE', 'IDLE'))

    while True:
        op = take(1)
        if op == 0x00:                  # XCOMPLETE
            break
        elif op == 0x01:                # XTDOMASK
            mask = vec(size)
        elif op in (0x02, 0x15):        # XSIR, XSIR2
            n = take(1 if op == 0x02 else 2)
            out.append(('SIR', n, vec(n), None, None))
            shifted()
        elif op == 0x03:                # XSDR
            out.append(('SDR', size, vec(size), None, None))
            shifted()
        elif op == 0x09:                # XSDRTDO
            tdi, tdo = vec(size), vec(size)
            m = (1 << size) - 1 if mask is None else mask
            out.append(('SDR', size, tdi, tdo & m if m else None, m or None))
            shifted()
        elif op == 0x04:                # XRUNTEST
            runtest = take(4)
        elif op == 0x07:                # XREPEAT
            take(1)
        elif op == 0x08:                # XSDRSIZE
            size, mask = take(4), None
        elif op == 0x12:                # XSTATE
            take(1)
        elif op in (0x13, 0x14):        # XENDIR, XENDDR
            assert take(1) in (0, 1)
        elif op == 0x16:                # XCOMMENT
            pos = data.index(0, pos) + 1
        elif op == 0x17:                # XWAIT
            ws, es, us = XSTATES[take(1)], XSTATES[take(1)], take(4)
            out.append(('WAIT', us, ws, es))
        else:
            raise AssertionError('XSVF instruction 0x%02x' % op)
    assert pos == len(data), 'data after XCOMPLETE'
    return out


def same_commands(svf_path, xsvf_path):
    """The XSVF file shifts what the SVF file shifts, expects the same and
    waits as long, in the same states (waits of no time left out)."""
    a = [c for c in svf_commands(Path(svf_path).read_text()) if c[0] != 'WAIT' or c[1]]
    b = [c for c in xsvf_commands(Path(xsvf_path).read_bytes()) if c[0] != 'WAIT' or c[1]]
    for i, (x, y) in enumerate(zip(a, b)):
        assert x == y, (svf_path, i, x, y)
    assert len(a) == len(b), (svf_path, len(a), len(b))
    return len(a)


def pad_rows(cells):
    """The POF bits rows 101 and 102 hold: bits 0 and 1 of every pad."""
    nbits, w, oe, first_pad = layout(cells)
    pads = DEVICES[cells][2]
    return {first_pad + 6 * p + b for p in range(pads) for b in (0, 1)}


def sirs(bindir, path):
    return [l.split()[-1] for l in run(bindir, '--trace', path).splitlines() if l.startswith('SIR')]


def main():
    bindir = Path(sys.argv[1]).resolve()
    checks = 0
    with tempfile.TemporaryDirectory(prefix='jed2svf-max7-') as tmp:
        tmp = Path(tmp)
        for cells, (nbits, w, pads, name) in DEVICES.items():
            bits = design(cells, cells)
            bits[nbits - 26] = 1                # the second clock is GCLK1 inverted
            rows = 107 + 4 * w + 4
            alen = rows + 110
            src = tmp / f'd{cells}.pof'
            src.write_bytes(pof(name, bits))
            secured = tmp / f's{cells}.pof'
            secured.write_bytes(pof(name, bits, security=1))
            svf = tmp / f'd{cells}.svf'
            run(bindir, '-o', svf, src)
            back = tmp / f'd{cells}.jed'
            run(bindir, '--to-jed', '-o', back, svf)
            assert jed_bits(back, nbits) == bits, cells
            assert not re.search(r'\*G1\b', Path(back).read_text())
            checks += 1
            ver = tmp / f'v{cells}.svf'
            run(bindir, '--mode', 'verify', '-o', ver, src)
            run(bindir, '--to-jed', '-o', back, ver)
            assert jed_bits(back, nbits) == bits, cells
            # on its own the verify reads in mode 03A, after a program in
            # 036 and 032
            ir = sirs(bindir, ver)
            assert '036' not in ir and '032' not in ir and ir.count('03a') > rows, cells
            assert '036' in sirs(bindir, svf) and '032' in sirs(bindir, svf)
            checks += 1
            # back into a POF of the part, which jedsim reads
            again = tmp / f'a{cells}.pof'
            out = run(bindir, '--to-jed', '-o', again, svf, code=2)
            assert 'package' in out, out
            run(bindir, '--to-jed', '-d', name, '-o', again, svf)
            assert packets(again)[17] == packets(src)[17], cells
            assert packets(again)[2] == (name + '\0').encode()
            assert packets(again)[5] == b'\0\0'
            checks += 1

            trace = run(bindir, '--trace', svf).splitlines()
            ir = [l.split()[-1] for l in trace if l.startswith('SIR')]
            assert ir[0] == '071' and ir[-2:] == ['079', '03e'], ir[:3]
            assert ir.count('00a') == rows + 1, (ir.count('00a'), rows)
            ident = 1 << 107 | 1 << (alen - 1)
            sdrs = [l for l in trace if l.startswith('SDR')]
            assert sdrs[0] == 'SDR %d TDI %0*x' % (alen, (alen + 3) // 4, ident), sdrs[0]
            row0 = 1 << 106 | 1 << (alen - 2)
            assert 'SDR %d TDI %0*x' % (alen, (alen + 3) // 4, row0) in sdrs
            assert 'RUNTEST DRPAUSE 50 TCK ENDSTATE DRPAUSE' in trace
            checks += 1

            # the security bit: the row with only bit n-109 of the address
            # set, programmed with zeros after the verify, and an 03E
            # before it (--protect) or after it (the POF's own bit)
            sec_addr = 'SDR %d TDI %0*x' % (alen, (alen + 3) // 4, 1 << (alen - 109))
            for k, (path, args) in enumerate(((src, ['--protect']), (secured, []))):
                out = tmp / f'p{cells}{k}.svf'
                run(bindir, *args, '-o', out, path)
                trace = run(bindir, '--trace', out).splitlines()
                at = trace.index(sec_addr)
                assert at > max(i for i, l in enumerate(trace) if l.startswith('SIR 10 TDI 032'))
                tail = [l.split()[-1] for l in trace if l.startswith('SIR')][-10:]
                want = ['01e', '012', '016', '01a', '006', '00a', '012']
                assert tail == (['03e'] + want + ['079', '03e'] if args else want + ['03e', '079', '03e']), \
                    (k, tail)
                # both data words of the row are zeros
                zeros = 'SDR %d TDI %0*x' % (40 * cells // 16, 10 * cells // 16, 0)
                assert trace[at + 5] == zeros and trace[at + 8] == zeros, trace[at:at + 9]
                run(bindir, '--to-jed', '-o', back, out)
                assert jed_bits(back, nbits) == bits and re.search(r'\*G1\b', Path(back).read_text()), k
                run(bindir, '--to-jed', '-d', name, '-o', again, out)
                assert packets(again)[5] == b'\1\0' and packets(again)[17] == packets(src)[17], k
                checks += 1
            # the POF's security bit concerns only a program: a verify of
            # such a POF reads as for any other
            run(bindir, '--mode', 'verify', '-o', tmp / 'sv.svf', secured)
            assert Path(tmp / 'sv.svf').read_text().replace('s%d.pof' % cells, 'd%d.pof' % cells) == \
                Path(ver).read_text()
            checks += 1

            # an erase on its own clears rows 101 and 102 again
            era = tmp / f'e{cells}.svf'
            run(bindir, '--mode', 'erase', '-o', era, src)
            ir = sirs(bindir, era)
            assert ir.count('00e') == 1 and ir.count('00a') == 3 and '022' in ir, ir
            run(bindir, '--to-jed', '-o', back, era)
            cleared = pad_rows(cells)
            got = jed_bits(back, nbits)
            assert all(got[i] == (0 if i in cleared else 1) for i in range(nbits - 27)), cells
            checks += 1

            # the blank check reads every row but 101 and 102 in mode 03A,
            # expecting ones
            blank = tmp / f'b{cells}.svf'
            run(bindir, '--mode', 'blank', '-o', blank, src)
            ir = sirs(bindir, blank)
            assert '00a' not in ir and '036' not in ir and '032' not in ir, cells
            for r in range(rows):
                if r < 107:
                    a = 1 << (106 - r) | 1 << (alen - 2 - r)
                else:
                    a = 1 << (alen - 110 - (r - 107))
                line = 'SDR %d TDI %0*x' % (alen, (alen + 3) // 4, a)
                assert (line in run(bindir, '--trace', blank)) == (r not in (101, 102)), (cells, r)
            out = run(bindir, '--to-jed', '-o', back, blank, code=1)
            assert 'neither erased, programmed nor verified' in out, out
            assert all(jed_bits(back, nbits)[:nbits - 27]), cells
            checks += 1

            # without the bulk erase
            ne = tmp / f'n{cells}.svf'
            run(bindir, '--no-erase', '-o', ne, src)
            assert '00e' not in sirs(bindir, ne) and sirs(bindir, ne).count('00a') == rows
            run(bindir, '--to-jed', '-o', back, ne)
            assert jed_bits(back, nbits) == bits, cells
            checks += 1

            # every mode as XSVF: the commands of the SVF file, and played
            # back the same bits
            for k, (path, args) in enumerate([(src, []), (src, ['--protect']), (src, ['--no-erase']),
                                              (src, ['--mode', 'erase']), (src, ['--mode', 'blank']),
                                              (src, ['--mode', 'verify']), (secured, [])]):
                a, b = tmp / f'x{k}.svf', tmp / f'x{k}.xsvf'
                run(bindir, *args, '-o', a, path)
                run(bindir, *args, '-o', b, path)
                assert same_commands(a, b) > 50, (cells, args)
                code = 1 if 'blank' in args else 0
                run(bindir, '--to-jed', '-o', tmp / 'xa.jed', a, code=code)
                run(bindir, '--to-jed', '-o', tmp / 'xb.jed', b, code=code)
                ta, tb = (Path(tmp / f).read_text() for f in ('xa.jed', 'xb.jed'))
                assert jed_bits(tmp / 'xa.jed', nbits) == jed_bits(tmp / 'xb.jed', nbits), (cells, args)
                assert bool(re.search(r'\*G1\b', ta)) == bool(re.search(r'\*G1\b', tb)), (cells, args)
                checks += 1
        # the XSVF waits in Pause-DR: XWAIT 06 06, 50 us at 1 MHz
        assert bytes([0x17, 6, 6, 0, 0, 0, 50]) in Path(tmp / 'x0.xsvf').read_bytes()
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
            (pof(DEVICES[32][3], design(32, 3)[:-27] + [0] * 27), [], 'device bit'),
            (pof(DEVICES[32][3], design(32, 4)), ['--protect', '--mode', 'erase'], 'security bit'),
            (pof(DEVICES[32][3], design(32, 4)), ['--protect', '--mode', 'blank'], 'security bit'),
            (pof(DEVICES[64][3], design(64, 4)), ['--protect', '--mode', 'verify'], 'security bit'),
        ]
        for k, (data, args, words) in enumerate(refusals):
            src = tmp / f'r{k}.pof'
            src.write_bytes(data)
            out = run(bindir, *args, '-o', tmp / f'r{k}.out', src, code=2)
            assert words in out, (k, out)
            assert not (tmp / f'r{k}.out').exists()
            checks += 1
    print(f'PASS: {checks} jed2svf MAX 7000S checks')
    return 0


if __name__ == '__main__':
    sys.exit(main())
