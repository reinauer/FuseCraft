#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, FuseCraft team
"""Round trips of jed2svf: fuse map -> SVF / XSVF -> fuse map.

Every map is written as SVF and as XSVF, both are played back with
--to-jed, and the maps that come back must have the fuses of the original.

ATF150x: the maps fit1502, fit1504 and fit1508 write for a test design in
every package, and maps with random fuses.  Around them: the verify, erase
and blank check files, the read protection, the SVF forms of other tools
(carried-over values, comments, a chain, values across lines, Pause-DR as
end state), partial data shifts in XSVF, and files the playback must find
fault with.

XC9500XL and XC9500: the maps of tests/xc95xl and tests/xc9500, and those
xc95fit writes for the designs of tests/xc95fit on every device; then the
other modes, the read protection, a failed verify, a short wait and the
revision the IDCODE check accepts (--any-revision).

ispMACH 4000: maps with random fuses on every die; the USERCODE of the U
field, the read protection, the other modes, a failed verify, short waits,
an instruction that never reaches Update-IR, the IDCODE check and finding
the device from it.  With FUSECRAFT_LC4K_CORPUS naming a directory of
ispMACH 4000 projects, every fuse map in it makes the round trip, and the
SVF files in it are played back and compared with the maps beside them.
"""
import gzip
import json
import os
from pathlib import Path
import random
import re
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
suffix = '.exe' if os.name == 'nt' else ''
library = bindir.parent / 'share/fusecraft/fusecraft.dl'
checks = 0

DESIGN = """Name cnt; Partno 00; Date 01/01/26; Revision 01; Designer test;
Company test; Assembly none; Location none; Device {device};
PIN = clk; PIN = rst; PIN = en; PIN = [a0..3]; PIN = [q0..5]; PIN = y; PIN = z;
q0.d = !q0 & en # q0 & !en;
q1.d = q1 $ (q0 & en);
q2.d = q2 $ (q1 & q0 & en);
q3.d = q3 $ (q2 & q1 & q0 & en);
q4.d = q4 $ (q3 & q2 & q1 & q0 & en);
q5.d = q5 $ (q4 & q3 & q2 & q1 & q0 & en);
[q0..5].ck = clk;
[q0..5].ar = rst;
y = a0 & a1 # !a2 & a3;
z = a0 $ a1 $ a2 $ a3;
z.oe = en;
"""

PACKAGES = ['f1502plcc44', 'f1502tqfp44', 'f1502ispplcc44', 'f1502isptqfp44',
            'f1504plcc44', 'f1504plcc68', 'f1504plcc84', 'f1504tqfp44', 'f1504tqfp100',
            'f1504ispplcc84', 'f1504isptqfp100',
            'f1508plcc84', 'f1508tqfp100', 'f1508qfp100', 'f1508plcc68', 'f1504qfp100', 'f1508pqfp160', 'f1508ispplcc84',
            'f1508isppqfp160']

# fuses, the first fuse of the JTAG word, reserved fuses at the end
ATF = {'ATF1502AS': (16808, 16782, 6), 'ATF1504AS': (34192, 34166, 6), 'ATF1508AS': (74136, 74114, 2)}


def run(tool, *args, code=0, cwd=None, error=None, env=None):
    global checks
    p = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)], cwd=cwd,
                       capture_output=True, text=True, errors='replace', timeout=120, stdin=subprocess.DEVNULL,
                       env=env)
    assert p.returncode == code, (tool, args, p.returncode, p.stdout, p.stderr)
    if error is not None:
        assert error in p.stderr, (tool, args, p.stderr)
    checks += 1
    return p


def same_fuses(a, b):
    run('jedinspect', '--diff', a, '--limit', 4, b)


def round_trip(jed, work, *options):
    """jed -> SVF and XSVF -> jed; the fuses must come back"""
    for ext in ('svf', 'xsvf'):
        out = work / f'{jed.stem}.{ext}'
        back = work / f'{jed.stem}-{ext}.jed'
        run('jed2svf', *options, '-o', out, jed)
        run('jed2svf', '--to-jed', '-o', back, out)
        same_fuses(jed, back)
    return work / f'{jed.stem}.svf'


def write_map(path, bits, device):
    path.write_bytes(b'\x02Device ' + device.encode() + b'\r\n*QF%d*F0*L0 ' % len(bits) +
                     bits.encode() + b'*\x030000')


def random_map(device, seed):
    n, jtag, reserved = ATF[device]
    r = random.Random(seed)
    bits = [r.choice('01') for _ in range(n)]
    bits[n - reserved:] = '0' * reserved
    bits[jtag:jtag + 4] = '1111'     # JTAG pins kept, no read protection
    return ''.join(bits)


def erased_map(device):
    n, jtag, reserved = ATF[device]
    return '1' * (n - reserved) + '0' * reserved


def svf_variants(text):
    """The same commands as other tools write them"""
    lines = text.splitlines()
    out = ['! another comment style', 'hir 3 tdi (7);', 'tir 1 tdi (1);', 'hdr 2 tdi (0);',
           'tdr 1 tdi (0);', 'enddr drpause;']
    prev = {}
    for line in lines:
        m = re.match(r'(SIR|SDR) (\d+) TDI \(([0-9a-f]+)\)(.*);$', line)
        if m:
            kind, length, tdi, rest = m.groups()
            # SVF carries TDI and MASK over from the last shift of the
            # same kind while the length stays the same
            mask = re.search(r'MASK \(([0-9a-f]+)\)', rest)
            if mask and prev.get(kind + 'mask') == (length, mask.group(1)):
                rest = rest.replace(f' MASK ({mask.group(1)})', '')
            if mask:
                prev[kind + 'mask'] = (length, mask.group(1))
            elif prev.get(kind + 'mask', (length,))[0] != length:
                prev.pop(kind + 'mask', None)
            if prev.get(kind) == (length, tdi):
                line = f'{kind.lower()} {length}{rest};'
            else:
                # a long value across lines
                tdi_text = tdi if len(tdi) < 20 else tdi[:10] + '\n    ' + tdi[10:]
                line = f'{kind.lower()} {length} tdi ({tdi_text}){rest};'
            prev[kind] = (length, tdi)
        elif line.startswith('ENDDR'):
            continue
        out.append(line)
    return '\n'.join(out) + '\n'


def xsvf_split_shift(data):
    """Turn the first XSDRTDO that compares nothing into XSDRB + XSDRE"""
    i, size = 0, 0
    out = bytearray()
    done = False
    while i < len(data):
        op = data[i]
        if op == 0x00:
            out += data[i:]
            break
        nb = (size + 7) // 8
        if op == 0x07:
            n = 2
        elif op == 0x04:
            n = 5
        elif op == 0x02:
            n = 2 + (data[i + 1] + 7) // 8
        elif op == 0x08:
            size = int.from_bytes(data[i + 1:i + 5], 'big')
            n = 5
        elif op == 0x01:
            n = 1 + nb
            mask = data[i + 1:i + 1 + nb]
        elif op == 0x09:
            n = 1 + 2 * nb
            if not done and size > 16 and not any(mask):
                value = int.from_bytes(data[i + 1:i + 1 + nb], 'big')
                low = 8
                high = size - low
                out += bytes([0x08]) + low.to_bytes(4, 'big') + bytes([0x0c, value & 0xff])
                out += bytes([0x08]) + high.to_bytes(4, 'big') + bytes([0x0e])
                out += (value >> low).to_bytes((high + 7) // 8, 'big')
                out += bytes([0x08]) + size.to_bytes(4, 'big') + bytes([0x01]) + bytes(nb)
                done = True
                i += n
                continue
        elif op in (0x12, 0x13, 0x14):
            n = 2
        elif op == 0x17:
            n = 7
        else:
            raise AssertionError(f'unexpected XSVF instruction {op:#x}')
        out += data[i:i + n]
        i += n
    assert done
    return bytes(out)


def jed_fuses(path):
    """the fuses of a JEDEC file, as a string of 0 and 1"""
    text = path.read_text(errors='replace')
    text = text[text.index('\x02') + 1:text.index('\x03')]
    fields = [f.strip() for f in text.split('*')]
    n = next(int(f[2:]) for f in fields if f.startswith('QF'))
    default = next((f[1] for f in fields if re.fullmatch(r'F[01]', f)), '0')
    bits = [default] * n
    for f in fields:
        if f.startswith('L'):
            a, v = f[1:].split(None, 1)
            v = re.sub(r'\s', '', v)
            bits[int(a):int(a) + len(v)] = v
    return ''.join(bits)


def xc95(root):
    work = root / 'xc95'
    work.mkdir()
    tests = Path(__file__).resolve().parent
    maps = []
    for d in ('xc95xl', 'xc9500'):
        for gz in sorted((tests / d).glob('*.jed.gz')):
            jed = work / gz.name[:-3]
            jed.write_bytes(gzip.decompress(gz.read_bytes()))
            maps.append(jed)
    # maps of xc95fit
    for name, parts in (('fit_count', []), ('fit_bidir', ['xc9536-pc44', 'xc95216-hq208']),
                        ('fit_locks', []), ('fit_xc95', ['xc9572-pc84', 'xc95108-pc84', 'xc95144-tq100',
                                                         'xc95288-hq208'])):
        fit = work / name
        fit.mkdir()
        (fit / (name + '.pld')).write_text((tests / 'xc95fit' / (name + '.pld')).read_text())
        run('cupl', '-jx', name + '.pld', cwd=fit)
        maps.append(fit / (name + '.jed'))
        for part in parts:
            run('xc95fit', name + '.pla', '-p', part, '-o', part + '.jed', cwd=fit)
            maps.append(fit / (part + '.jed'))
    devices = set()
    for jed in maps:
        round_trip(jed, jed.parent)
        devices.add(re.search(r'N DEVICE (XC\d+(?:XL)?)', jed.read_text(errors='replace')).group(1))
    assert devices == {'XC9536XL', 'XC9572XL', 'XC95144XL', 'XC95288XL', 'XC9536', 'XC9572',
                       'XC95108', 'XC95144', 'XC95216', 'XC95288'}, devices

    for name, protected in (('oe-xc9536xlpc44', [2430, 2438]),
                            ('oe-xc9536pc44', [1218, 7374, 9072 + 1218, 9072 + 7374])):
        jed = work / (name + '.jed')
        fuses = jed_fuses(jed)
        xl = 'xl' in name
        erased = work / (name + '-erased.jed')
        write_map(erased, ('0' if xl else '1') * len(fuses), 'erased')
        for mode in ('erase', 'blank'):
            out = work / f'{name}.{mode}.xsvf'
            run('jed2svf', '--mode', mode, '-o', out, jed)
            run('jed2svf', '--to-jed', '-o', work / 'back.jed', out)
            same_fuses(erased, work / 'back.jed')
        # a verify leaves out the write protection bits: they stay unknown
        run('jed2svf', '--mode', 'verify', '-o', work / 'verify.svf', jed)
        run('jed2svf', '--to-jed', '-o', work / 'back.jed', work / 'verify.svf', code=1,
            error=f'{4 if xl else 2} fuses are neither erased')
        same_fuses(jed, work / 'back.jed')     # the map leaves them erased
        run('jed2svf', '--mode', 'verify', '--protect', '-o', work / 'verify.svf', jed, code=2,
            error='read-protected')
        # the read protection of every block
        run('jed2svf', '--protect', '-o', work / 'protect.svf', jed)
        run('jed2svf', '--to-jed', '-o', work / 'back.jed', work / 'protect.svf')
        back = jed_fuses(work / 'back.jed')
        assert [i for i in range(len(fuses)) if fuses[i] != back[i]] == protected, name
        assert all(back[i] == ('1' if xl else '0') for i in protected)

        # faults the playback finds
        text = round_trip(jed, work).read_text()
        bad = work / 'bad.svf'
        m = re.compile(r'TDO \(([0-9a-f]+)\) MASK').search(text, text.index('// Verify') + 300)
        flipped = m.group(1)[:-2] + '%02x' % (int(m.group(1)[-2:], 16) ^ 0x10)
        bad.write_text(text[:m.start(1)] + flipped + text[m.end(1):])
        run('jed2svf', '--to-jed', '-o', work / 'bad.jed', bad, code=1, error='TDO of the data shift')
        wait = 'RUNTEST 20000 TCK;' if xl else 'RUNTEST 640 TCK;'
        bad.write_text(text.replace(wait, 'RUNTEST 100 TCK;', 1))
        run('jed2svf', '--to-jed', '-o', work / 'bad.jed', bad, code=1,
            error='it needs %s ms' % ('20' if xl else '0.64'))

    # the IDCODE check: the XC9500 requires revision 2 unless --any-revision
    # is given; the XC9500XL accepts every revision
    for name, mask in (('oe-xc9536pc44', 'ffffffff'), ('oe-xc9536xlpc44', '0fffffff')):
        jed = work / (name + '.jed')
        for options, want in (([], mask), (['--any-revision'], '0fffffff')):
            out = work / 'idcode.svf'
            run('jed2svf', *options, '-o', out, jed)
            m = re.search(r'SIR 8 TDI \(fe\);\nSDR 32 TDI \(00000000\) TDO \(([0-9a-f]{8})\) MASK \(([0-9a-f]{8})\);',
                          out.read_text())
            assert m and m.group(2) == want, (name, options, m and m.groups())
            assert name.endswith('xlpc44') or m.group(1)[0] == '2', m.group(1)
            run('jed2svf', '--to-jed', '-o', work / 'back.jed', out)
            same_fuses(jed, work / 'back.jed')

    # 186624 fuses: an XC95216 or an XC95288XL; the map must name it
    jed = work / 'oe-xc95216hq208.jed'
    nameless = work / 'nameless.jed'
    write_map(nameless, jed_fuses(jed), 'none')
    run('jed2svf', '-o', work / 'nameless.svf', nameless, code=2, error='cannot tell the device')
    run('jed2svf', '-d', 'XC95216', '-o', work / 'nameless.svf', nameless)
    run('jed2svf', '--to-jed', '-o', work / 'back.jed', work / 'nameless.svf')
    same_fuses(jed, work / 'back.jed')


# one part per die, named as the Device line of a fuse map may name it
LC4K = [('LC4032V', 17200), ('LC4032ZE', 17200), ('lc4064v-tq44', 33440), ('LC4064ZC', 35600),
        ('LC4064ZE', 35600), ('LC4128C', 74000), ('LC4128ZE', 74000), ('LC4256B', 151240),
        ('LC4256ZE', 151240), ('lc4256c-fp256b', 162400), ('LC4384V', 248520), ('LC4512C', 345040),
        ('lc4512v-tq176', 345040)]


def lc4k_map(path, device, n, seed, fields=b''):
    r = random.Random(seed)
    bits = ''.join(r.choice('01') for _ in range(n))
    path.write_bytes(b'\x02Device ' + device.encode() + b'\r\n*QF%d*' % n + fields + b'F0*L0 ' +
                     bits.encode() + b'*\x030000')
    return bits


def jed_qf(data):
    m = re.search(rb'\*\s*QF(\d+)', data)
    return int(m.group(1)) if m else 0


def lc4k_corpus(root, corpus):
    """the fuse maps and SVF files of real ispMACH 4000 projects"""
    work = root / 'lc4k-corpus'
    work.mkdir()
    sizes = {n for _, n in LC4K}
    maps = []
    for path in sorted(corpus.rglob('*')):
        if path.suffix.lower() != '.jed' or not path.is_file():
            continue
        data = path.read_bytes()
        if jed_qf(data) not in sizes:
            continue
        # copies of shared files often lost their line ends: no
        # transmission checksum
        end = data.rfind(b'\x03')
        jed = work / f'm{len(maps)}.jed'
        jed.write_bytes(data[:end + 1] + b'0000' if end >= 0 else data)
        round_trip(jed, work)
        maps.append((path.parent, jed_fuses(jed)))
    played = matched = 0
    for path in sorted(corpus.rglob('*')):
        if path.suffix.lower() not in ('.svf', '.xsvf') or not path.is_file():
            continue
        back = work / f'p{played}.jed'
        run('jed2svf', '--to-jed', '-o', back, path)
        fuses = jed_fuses(back)
        matched += any(d == path.parent and f == fuses for d, f in maps)
        played += 1
    assert maps and played and matched, (len(maps), played, matched)
    print(f'jed2svf: ispMACH 4000 corpus: {len(maps)} maps, {played} files played, {matched} match their map')


def lc4k_flows(work, jed, text):
    """Files that program and read in other orders: each row programmed and
    read back in turn, and a verify that addresses every row itself"""
    fuses = jed_fuses(jed)
    rows = int(re.search(r'SIR 8 TDI \(01\);\nSDR (\d+) ', text).group(1))    # the address register
    cols = len(fuses) // rows
    idcode = re.search(r'TDO \(([0-9a-f]{8})\)', text).group(1)

    def row(r):
        return '%x' % int(fuses[r * cols:(r + 1) * cols][::-1], 2)

    def wait(t):
        return f'RUNTEST IDLE 3 TCK {t} SEC;'
    head = ['ENDIR IRPAUSE;', 'ENDDR DRPAUSE;', 'STATE IDLE;', 'SIR 8 TDI (16);',
            f'SDR 32 TDI (ffffffff) TDO ({idcode}) MASK (0fffffff);',
            'SIR 8 TDI (15);', wait('2E-2'), 'SIR 8 TDI (03);', wait('1E-1'), 'SIR 8 TDI (14);', wait('1E-2')]
    both = head + ['SIR 8 TDI (21);', 'STATE IDLE;', 'SIR 8 TDI (27);', f'SDR {cols} TDI ({row(0)});', wait('1.3E-2'),
                   'SIR 8 TDI (2a);', wait('1E-3')]
    for r in range(1, rows):
        both += [f'SDR {cols} TDI ({row(r)}) TDO ({row(r - 1)});', 'SIR 8 TDI (27);', wait('1.3E-2'),
                 'SIR 8 TDI (2a);', wait('1E-3')]
    both += [f'SDR {cols} TDI ({(1 << cols) - 1:x}) TDO ({row(rows - 1)});', 'SIR 8 TDI (1e);', wait('2E-1')]
    addressed = head[:5] + ['SIR 8 TDI (15);', wait('2E-2')]
    for r in range(rows):
        addressed += ['SIR 8 TDI (01);', f'SDR {rows} TDI ({1 << (rows - 1 - r):x});', 'SIR 8 TDI (2a);',
                      wait('1E-3'), f'SDR {cols} TDI (0) TDO ({row(r)});']
    for name, lines in (('both', both), ('addressed', addressed)):
        path = work / f'{name}.svf'
        path.write_text('\n'.join(lines) + '\n')
        run('jed2svf', '--to-jed', '-o', work / 'back.jed', path)
        same_fuses(jed, work / 'back.jed')


def lc4k(root):
    work = root / 'lc4k'
    work.mkdir()
    for k, (device, n) in enumerate(LC4K):
        jed = work / f'{device}.jed'
        lc4k_map(jed, device, n, k)
        round_trip(jed, work)

    for device, n in (('LC4032ZE', 17200), ('lc4064v-tq44', 33440), ('LC4256B', 151240)):
        jed = work / f'{device}.jed'
        fuses = jed_fuses(jed)
        text = (work / f'{device}.svf').read_text()

        # verify: the fuses come from what the file expects to read
        run('jed2svf', '--mode', 'verify', '-o', work / 'verify.svf', jed)
        run('jed2svf', '--to-jed', '-o', work / 'back.jed', work / 'verify.svf')
        same_fuses(jed, work / 'back.jed')
        erased = work / 'erased.jed'
        write_map(erased, '1' * n, device)
        for mode in ('erase', 'blank'):
            out = work / f'{mode}.xsvf'
            run('jed2svf', '--mode', mode, '-o', out, jed)
            run('jed2svf', '--to-jed', '-o', work / 'back.jed', out)
            same_fuses(erased, work / 'back.jed')
        run('jed2svf', '--no-erase', '--no-verify', '-o', work / 'plain.svf', jed)
        run('jed2svf', '--to-jed', '-o', work / 'back.jed', work / 'plain.svf', code=1,
            error='neither erased, programmed nor verified')

        # the USERCODE of the U field, in its forms
        for field, value in ((b'UH0000C2A5*', 0xc2a5), (b'U' + b'01' * 16 + b'*', 0x55555555),
                             (b'UAab12*', 0x61623132)):
            ujed = work / 'usercode.jed'
            lc4k_map(ujed, device, n, 7, field)
            for ext in ('svf', 'xsvf'):
                out = work / f'usercode.{ext}'
                run('jed2svf', '-o', out, ujed)
                run('jed2svf', '--to-jed', '-o', work / 'back.jed', out)
                same_fuses(ujed, work / 'back.jed')
                assert b'*UH%08X' % value in work.joinpath('back.jed').read_bytes(), (field, value)
            assert f'SDR 32 TDI ({value:08x});' in work.joinpath('usercode.svf').read_text()
        lc4k_map(work / 'bad.jed', device, n, 7, b'UH123456789*')
        run('jed2svf', '-o', work / 'bad.svf', work / 'bad.jed', code=2, error='not a 32-bit USERCODE')

        # the read protection: not a fuse, the G1 field of the map played back
        for how in ('option', 'G1'):
            if how == 'option':
                source, options = jed, ['--protect']
            else:
                source, options = work / 'g1.jed', []
                source.write_bytes(jed.read_bytes().replace(b'*F0*', b'*G1*F0*'))
            run('jed2svf', *options, '-o', work / 'protect.svf', source)
            run('jed2svf', '--to-jed', '-o', work / 'back.jed', work / 'protect.svf')
            same_fuses(jed, work / 'back.jed')
            assert b'*G1' in work.joinpath('back.jed').read_bytes()
        assert b'*G1' not in work.joinpath(f'{device}-svf.jed').read_bytes()
        run('jed2svf', '--mode', 'verify', '--protect', '-o', work / 'bad.svf', jed, code=2,
            error='read-protected')

        # faults the playback finds
        bad = work / 'bad.svf'
        m = re.compile(r'TDO \(([0-9a-f]+)\) MASK').search(text, text.index('// Verify'))
        flipped = m.group(1)[:-1] + '%x' % (int(m.group(1)[-1], 16) ^ 1)
        bad.write_text(text[:m.start(1)] + flipped + text[m.end(1):])
        run('jed2svf', '--to-jed', '-o', work / 'bad.jed', bad, code=1, error='TDO of the data shift')
        for wait, short, need in (('1.30E-02', '1.00E-03', '13 ms'), ('1.00E-03', '1.00E-04', '1 ms'),
                                  ('2.00E-01', '5.00E-02', '100 ms')):
            bad.write_text(text.replace(f'RUNTEST IDLE 3 TCK {wait} SEC;', f'RUNTEST IDLE 3 TCK {short} SEC;', 1))
            run('jed2svf', '--to-jed', '-o', work / 'bad.jed', bad, code=1, error=f'it needs {need}')
        # the erase is known to work in 100 ms
        bad.write_text(text.replace('RUNTEST IDLE 3 TCK 2.00E-01 SEC;', 'RUNTEST IDLE 3 TCK 1.00E-01 SEC;', 1))
        run('jed2svf', '--to-jed', '-o', work / 'bad.jed', bad)
        # without the way through Update-IR, ISC_ADDRESS_INIT never takes effect
        bad.write_text(text.replace('SIR 8 TDI (21);\nSTATE IDLE;\n', 'SIR 8 TDI (21);\n', 1))
        run('jed2svf', '--to-jed', '-o', work / 'bad.jed', bad, code=1, error='without an address')
        # another device named: the IDCODE differs
        run('jed2svf', '--to-jed', '-d', 'LC4128V', '-o', work / 'bad.jed', work / f'{device}.svf', code=1,
            error='TDO of the data shift')

        # the SVF of other tools, and XSVF with a shift in parts
        lc4k_flows(work, jed, text)
        other = work / 'other.svf'
        other.write_text(svf_variants(text))
        run('jed2svf', '--to-jed', '-o', work / 'other.jed', other)
        same_fuses(jed, work / 'other.jed')
        split = work / 'split.xsvf'
        split.write_bytes(xsvf_split_shift(work.joinpath(f'{device}.xsvf').read_bytes()))
        run('jed2svf', '--to-jed', '-o', work / 'split.jed', split)
        same_fuses(jed, work / 'split.jed')

    # the IDCODE check: the revision of the ZC and ZE parts and of the
    # LC4256V/B/C unless --any-revision; the device found from the IDCODE
    for device, idcode, mask, found in (('LC4032V', '01805043', '0fffffff', 'LC4032V'),
                                        ('LC4064ZC', '1180c043', 'ffffffff', 'LC4064ZC'),
                                        ('LC4064ZE', '0180e043', 'ffffffff', 'LC4064ZE'),
                                        ('LC4256B', '11815043', '1fffffff', 'LC4256V'),
                                        ('lc4256c-fp256b', '01824043', '0fffffff', 'LC4256C')):
        jed = work / f'{device}.jed'
        for options, want in (([], mask), (['--any-revision'], '0fffffff')):
            out = work / 'idcode.svf'
            run('jed2svf', *options, '-o', out, jed)
            m = re.search(r'SIR 8 TDI \(16\);\nSDR 32 TDI \(ffffffff\) TDO \(([0-9a-f]{8})\) MASK \(([0-9a-f]{8})\);',
                          out.read_text())
            assert m and m.groups() == (idcode, want), (device, options, m and m.groups())
            run('jed2svf', '--to-jed', '-o', work / 'back.jed', out)
            same_fuses(jed, work / 'back.jed')
            assert f'*N DEVICE {found}\r'.encode() in work.joinpath('back.jed').read_bytes(), (device, found)
        # the map played back names its device
        run('jed2svf', '-o', work / 'again.svf', work / 'back.jed')

    # the fuse count does not tell the part
    nameless = work / 'nameless.jed'
    lc4k_map(nameless, 'unnamed', 35600, 1)
    nameless.write_bytes(nameless.read_bytes().replace(b'Device unnamed', b'no device'))
    run('jed2svf', '-o', work / 'nameless.svf', nameless, code=2, error='cannot tell the device')
    run('jed2svf', '-d', 'LC4064C', '-o', work / 'nameless.svf', nameless)
    run('jed2svf', '-d', 'LC4064C-T44', '-o', work / 'nameless.svf', nameless, code=2, error='fuses; the')
    run('jed2svf', '--to-jed', '-o', work / 'back.jed', work / 'nameless.svf')
    same_fuses(nameless, work / 'back.jed')

    corpus = os.environ.get('FUSECRAFT_LC4K_CORPUS')
    if corpus:
        lc4k_corpus(root, Path(corpus))


def main():
    with tempfile.TemporaryDirectory(prefix='jed2svf-') as tmp:
        root = Path(tmp)
        env = dict(os.environ, FITTERDIR=str(root / 'nofitters'), LIBCUPL=str(library))

        run('jed2svf', '--help')
        assert 'ATF1508AS' in run('jed2svf', '--list-devices').stdout
        assert 'XC95288XL' in run('jed2svf', '--list-devices').stdout
        assert 'LC4512C' in run('jed2svf', '--list-devices').stdout

        # fitted maps in every package
        for package in PACKAGES:
            work = root / package
            work.mkdir()
            (work / 'cnt.pld').write_text(DESIGN.format(device=package))
            run('cupl', '-jxm1', '-u', library, 'cnt.pld', cwd=work, env=env)
            p = run('jed2svf', '-o', work / 'probe.svf', work / 'cnt.jed')
            assert ('JTAG OFF' in p.stderr) == ('isp' not in package), (package, p.stderr)
            round_trip(work / 'cnt.jed', work)

        # random maps
        for device in ATF:
            work = root / device
            work.mkdir()
            jed = work / 'random.jed'
            write_map(jed, random_map(device, device), device.lower())
            svf = round_trip(jed, work)
            text = svf.read_text()

            # a map without a device name: the fuse count tells
            bare = work / 'bare.jed'
            write_map(bare, random_map(device, 2), 'unnamed')
            bare.write_bytes(bare.read_bytes().replace(b'Device unnamed', b'no device'))
            round_trip(bare, work)

            # verify, erase, blank check
            run('jed2svf', '--mode', 'verify', '-o', work / 'verify.svf', jed)
            run('jed2svf', '--to-jed', '-o', work / 'verify.jed', work / 'verify.svf')
            same_fuses(jed, work / 'verify.jed')
            erased = work / 'erased.jed'
            write_map(erased, erased_map(device), device)
            for mode in ('erase', 'blank'):
                run('jed2svf', '--mode', mode, '-o', work / f'{mode}.xsvf', jed)
                run('jed2svf', '--to-jed', '-o', work / f'{mode}.jed', work / f'{mode}.xsvf')
                same_fuses(erased, work / f'{mode}.jed')

            # read protection: the one fuse differs
            n, jtag, reserved = ATF[device]
            for how in ('option', 'G1'):
                if how == 'option':
                    source, options = jed, ['--protect']
                else:
                    source, options = work / 'g1.jed', []
                    source.write_bytes(jed.read_bytes().replace(b'*F0*', b'*G1*F0*'))
                run('jed2svf', *options, '-o', work / 'protect.svf', source)
                run('jed2svf', '--to-jed', '-o', work / 'protect.jed', work / 'protect.svf')
                report = json.loads(run('jedinspect', '--json', '--diff', jed, work / 'protect.jed',
                                        code=1).stdout)
                assert report['comparison']['differences'] == [
                    {'fuse': jtag, 'left': 0, 'right': 1}], report['comparison']

            # without erase and verify the fuses the map leaves erased are unknown
            run('jed2svf', '--no-erase', '--no-verify', '-o', work / 'plain.svf', jed)
            run('jed2svf', '--to-jed', '-o', work / 'plain.jed', work / 'plain.svf', code=1,
                error='neither erased, programmed nor verified')

            # the SVF of other tools
            other = work / 'other.svf'
            other.write_text(svf_variants(text))
            run('jed2svf', '--to-jed', '-o', work / 'other.jed', other)
            same_fuses(jed, work / 'other.jed')

            # the XSVF with a shift in two parts
            xsvf = work / 'random.xsvf'
            split = work / 'split.xsvf'
            split.write_bytes(xsvf_split_shift(xsvf.read_bytes()))
            run('jed2svf', '--to-jed', '-o', work / 'split.jed', split)
            same_fuses(jed, work / 'split.jed')

            # SVF and XSVF shift the same bits
            def shifts(path):
                out = run('jed2svf', '--trace', path).stdout
                return [line for line in out.splitlines() if line.startswith(('SIR', 'SDR'))]
            assert shifts(svf) == shifts(xsvf)
            assert any(line.startswith('! ') for line in
                       run('jed2svf', '--trace', '--comments', svf).stdout.splitlines())

            # faults the playback finds
            bad = work / 'bad.svf'
            verify_at = text.index('// Verify')
            tdo = re.compile(r'TDO \(([0-9a-f]+)\)')
            m = tdo.search(text, verify_at)
            digit = m.group(1)[-1]
            flipped = m.group(1)[:-1] + ('0' if digit != '0' else '1')
            bad.write_text(text[:m.start(1)] + flipped + text[m.end(1):])
            run('jed2svf', '--to-jed', '-o', work / 'bad.jed', bad, code=1, error='TDO of the data shift')
            bad.write_text(text.replace('RUNTEST IDLE 3.00E-02 SEC;', 'RUNTEST IDLE 1.00E-03 SEC;', 1))
            run('jed2svf', '--to-jed', '-o', work / 'bad.jed', bad, code=1, error='it needs 30 ms')
            bad.write_text(text + 'PIO (HLX);\n')
            run('jed2svf', '--to-jed', '-o', work / 'bad.jed', bad, code=2, error='not supported')
            bad.write_text(text.replace('SDR 32 TDI (00000000)', 'SDR 32 TDI (100000000)', 1))
            run('jed2svf', '--to-jed', '-o', work / 'bad.jed', bad, code=2, error='more bits')
            # another device named: the IDCODE does not match
            other_device = 'ATF1508AS' if device != 'ATF1508AS' else 'ATF1502AS'
            run('jed2svf', '--to-jed', '-d', other_device, '-o', work / 'bad.jed', svf, code=1,
                error='TDO of the data shift')
            # the wrong device for a map
            run('jed2svf', '-d', other_device, '-o', work / 'bad.svf', jed, code=2, error='fuses; the')
            # ASV: the IDCODE has bit 16 set; found from the file
            asv = work / 'asv.svf'
            run('jed2svf', '-d', device + 'V', '-o', asv, jed)
            assert 'TDO (0151' in asv.read_text()
            run('jed2svf', '--to-jed', '-o', work / 'asv.jed', asv)
            same_fuses(jed, work / 'asv.jed')

        run('jed2svf', '-d', 'ATF1502BE', '-o', root / 'x.svf', root / 'ATF1502AS' / 'random.jed',
            code=2, error='BE')
        run('jed2svf', '--mode', 'fast', root / 'x.jed', code=2)
        run('jed2svf', '--to-jed', root / 'ATF1502AS' / 'random.svf', code=2, error='needs -o')
        xc95(root)
        lc4k(root)
    print(f'jed2svf: {checks} checks')


main()
