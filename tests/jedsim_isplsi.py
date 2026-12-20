# SPDX-License-Identifier: BSD-2-Clause
"""Build ispLSI 1000 register maps directly in JEDEC scan order."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import jedsim_isplsi2000  # noqa: E402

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


def setter(part, bits):
    """Set a fuse by strip, row and column as the decoder numbers them."""
    n = int(part[2:4])
    width = 10*n
    rows = len(bits) // width

    def set_bit(g, row, x, value):
        if g >= n//2:
            g, row = n-1-g, rows-1-row
        col = 20*g + x
        start = row*width + (width//2 if col % 2 else 0)
        bits[start + (width-1-col)//2] = 48 + value
    return set_bit


def stored(part, kind, line=1, invert=0):
    """Store the D pad of the register map (side 1 of A7) in its I/O
    cell, clocked by IOCLK1 from Y2 on the 1016."""
    bits = register(part)
    set_bit = setter(part, bits)
    # The register and latch take two fuses; the line and polarity one each.
    set_bit(7, 2, 17, kind == 'reg')
    set_bit(7, 0, 15, kind == 'reg')
    set_bit(7, 0, 16, line)
    set_bit(7, 0, 13, invert)
    # IOCLK1 from the Y2 pin; IOCLK0 from output 2 of the clock GLB B0.
    set_bit(7, 0, 9, 0)
    set_bit(7, 0, 19, 0)
    return bits


def stored_e(part, mode, select, clock):
    """Store the D pad of the 1032E register map (pad 31, side 1 of B7)
    in its I/O cell. The mode and select fields are written high bit
    first."""
    bits = register(part)
    set_bit = setter(part, bits)
    for j in range(4):
        set_bit(15, 0, 16 + j, mode >> (3 - j) & 1)
    for j in range(2):
        set_bit(15, 0, 10 + j, select >> (1 - j) & 1)
    for g, row, x in clock:
        set_bit(g, row, x, 0)
    return bits


def image(part, bits):
    return (f'\x02PART NAME : ispLSI{part}\n*QF{len(bits)}*G0*L0 '.encode()
            + bits + b'*\x030000')


def images():
    """The register maps of the 1000 parts, then one of each 2000 die."""
    yield from images1000()
    yield from jedsim_isplsi2000.images()


def images1000():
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
    for part, (name, meta) in zip(CASES, images1000()):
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
    assert found == {r.split()[0] for r in listed.splitlines() if r.startswith('isplsi1')}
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
    # With its second fuse set the C die takes the product line of
    # either half: line 0 is product 19 of A0 to A3, line 1 of A4 to A7.
    for line in (0, 1):
        bits = enable('1048C-50LQ128', line)
        setter('1048C-50LQ128', bits)(0, 1, 0, 1)
        if line:
            graph(image('1048C-50LQ128', bits), error='missing ispLSI output enable product')
        else:
            assert '!P21.oe  =>\n    P37\n' in text('1048C-50LQ128', bits)
    # The C die can bypass the output routing pool: cells 2j and 2j+1
    # of a megablock take outputs 2 and 3 of GLB j (j even).
    bits = register('1048C-50LQ128')
    set_bit = setter('1048C-50LQ128', bits)
    set_bit(0, 2, 9, 1)
    graph(image('1048C-50LQ128', bits), error='route and bypass disagree')
    set_bit(0, 1, 17, 1)
    assert 'P21  =>\n    GLBA0Q2\n' in text('1048C-50LQ128', bits)
    bits = register('1048-50LQ120')
    setter('1048-50LQ120', bits)(0, 2, 9, 1)
    graph(image('1048-50LQ120', bits), error='unsupported ispLSI output mode')

    # The 1016 I/O cells can register or latch their pads.
    part = '1016-60LJ44'
    out = text(part, stored(part, 'reg'))
    assert 'GLBA0Q0.d  =>\n    IOC15\n' in out, out
    assert 'IOC15.d  =>\n    P32\n' in out and 'IOC15.ck  =>\n    P33\n' in out, out
    assert 'IOC15.ar  =>\n    !P35\n' in out, out
    out = text(part, stored(part, 'reg', invert=1))
    assert '!IOC15.ck  =>\n    P33\n' in out, out
    # A latch is transparent while its clock is low.
    out = text(part, stored(part, 'latch'))
    assert 'IOC15.l  =>\n    P32\n' in out and '!IOC15.le  =>\n    P33\n' in out, out
    out = text(part, stored(part, 'latch', line=0, invert=1))
    assert 'IOC15.le  =>\n    GLBB0Q2\n' in out, out
    model = graph(image(part, stored(part, 'reg')))
    assert {p['pin'] for p in model['ports'] if p['read']} == {11, 32, 33, 35}
    # The fourth combination of the mode fuses is refused, and so is a
    # clock line driven by both of its sources.
    bits = stored(part, 'reg')
    setter(part, bits)(7, 0, 15, 0)
    graph(image(part, bits), error='unsupported ispLSI input mode')
    bits = stored(part, 'reg')
    setter(part, bits)(7, 0, 0, 0)
    graph(image(part, bits), error='multiple ispLSI clock line sources')
    # The pin source of IOCLK0 is Y1, which then is no reset pin.
    bits = stored(part, 'latch', line=0)
    set_bit = setter(part, bits)
    set_bit(7, 0, 19, 1)
    set_bit(7, 0, 10, 0)
    graph(image(part, bits), error='ispLSI Y1 is the reset pin')
    set_bit(15, 0, 120, 0)
    out = text(part, bits)
    assert '!IOC15.le  =>\n    P35\n' in out and '.ar' not in out, out

    # On the larger original dies two fuses code each I/O clock line:
    # IOCLK0 takes Y3 when both are intact, IOCLK1 Y2 when only the
    # second is programmed. The 1032 marks a stored pad with one more fuse.
    part = '1032-60LJ84'

    def stored32(line, fuses):
        bits = stored(part, 'reg', line=line)
        set_bit = setter(part, bits)
        for g, x in ((7, 9), (7, 19)):
            set_bit(g, 0, x, 1)
        set_bit(7, 2, 12, 1)
        for g, x in fuses:
            set_bit(g, 0, x, 0)
        return bits
    out = text(part, stored32(0, []))
    assert 'IOC15.d  =>\n    P41\n' in out and 'IOC15.ck  =>\n    P62\n' in out, out
    out = text(part, stored32(1, [(14, 10)]))
    assert 'IOC15.ck  =>\n    P63\n' in out, out
    # The codes for an unused line are refused.
    graph(image(part, stored32(0, [(14, 19)])), error='unknown ispLSI global clock source')
    graph(image(part, stored32(1, [])), error='unknown ispLSI global clock source')

    # The second half of the 1032 pads has its own lines: a stored pad
    # selects the first line, coded like IOCLK0, with its select fuse
    # intact, otherwise the second, coded like IOCLK1. Pad 38 reaches
    # input 6 of A0, which the register map's product now reads.
    def half(line, fuses):
        bits = register(part)
        set_bit = setter(part, bits)
        set_bit(0, 10, 15, 1)
        set_bit(0, 35, 15, 0)
        set_bit(0, 55, 8, 0)
        for row, x, value in ((2, 17, 1), (0, 15, 1), (0, 16, line), (2, 12, 1)):
            set_bit(19, row, x, value)
        for g, x in fuses:
            set_bit(g, 0, x, 0)
        return bits
    out = text(part, half(0, []))
    assert 'GLBA0Q0.d  =>\n    IOC38\n' in out, out
    assert 'IOC38.d  =>\n    P74\n' in out and 'IOC38.ck  =>\n    P62\n' in out, out
    out = text(part, half(0, [(15, 9), (15, 10)]))
    assert 'IOC38.ck  =>\n    P63\n' in out, out
    out = text(part, half(1, [(15, 19)]))
    assert 'IOC38.ck  =>\n    P62\n' in out, out
    out = text(part, half(1, [(15, 19), (16, 10)]))
    assert 'IOC38.ck  =>\n    GLBC0Q3\n' in out, out
    graph(image(part, half(1, [])), error='unknown ispLSI global clock source')

    # CLK1 of the larger original dies can come from output 0 of the
    # clock GLB.
    for part in ('1024-60LJ68', '1032-60LJ84', '1048-50LQ120'):
        n = int(part[2:4])
        bits = register(part)
        set_bit = setter(part, bits)
        for x in (4, 5):
            set_bit(0, 3, x, 1)
        set_bit(n//2 + 1, 0, 10, 0)
        out = text(part, bits)
        clock = 'GLB%s%uQ0' % ('ABCDEF'[n//16], n//2 % 8)
        assert 'GLBA0Q0.ck  =>\n    %s\n' % clock in out, (part, out)

    # On the 1016E, CLK1 takes Y1 with its fuse intact, which requires
    # Y1 to be a clock rather than the reset. The 1032E and 1048E code
    # CLK1 with two fuses: Y1, or output 0 of the clock GLB, here a
    # diverted product without inputs.
    for part, fuses, clock in (('1016E-80LJ44', [], 'P35'),
                               ('1032E-70LJ84', [(16, 3, 5), (16, 6, 13)], '1'),
                               ('1048E-50LQ128', [(23, 3, 5), (24, 6, 13)], '1')):
        bits = register(part)
        set_bit = setter(part, bits)
        set_bit(0, 3, 10, 0)
        set_bit(0, 3, 11, 1)
        for g, row, x in fuses:
            set_bit(g, row, x, 0)
        if part.startswith('1016'):
            graph(image(part, bits), error='ispLSI Y1 is the reset pin')
            set_bit(15, 3, 0, 0)
        out = text(part, bits)
        assert 'GLBA0Q0.ck  =>\n    %s\n' % clock in out, (part, out)

    # On the E die the second bank keeps the high bit of its XOR select
    # in fuse 5 of row 4; fuse 6 belongs to the first bank. Drive pad 2
    # from output 2 of A0, a sum with no products XORed with product 4.
    part = '1016E-80LJ44'
    bits = register(part)
    set_bit = setter(part, bits)
    for g, row, x in ((1, 1, 8), (1, 2, 1), (0, 3, 7), (0, 4, 5), (0, 6, 4), (0, 12, 4)):
        set_bit(g, row, x, 0)
    out = text(part, bits)
    assert 'P17  =>\n    GLBA0Q2\n' in out, out
    assert 'GLBA0Q2  =>\n    ( 0 )\n  $ ( P32 )\n' in out, out
    # Both select fuses intact is a plain sum, here empty.
    set_bit(0, 4, 5, 1)
    assert 'P17  =>\n    0\n' in text(part, bits)

    # The E die registers a pad on IOCLK0, here taken from the Y2 pin,
    # or latches it on IOCLK1 from Y3.
    part = '1032E-70LJ84'
    out = text(part, stored_e(part, 14, 2, [(16, 3, 14)]))
    assert 'GLBA0Q0.d  =>\n    IOC31\n' in out, out
    assert 'IOC31.d  =>\n    P60\n' in out and 'IOC31.ck  =>\n    P63\n' in out, out
    out = text(part, stored_e(part, 12, 1, [(15, 3, 18)]))
    assert 'IOC31.l  =>\n    P60\n' in out and '!IOC31.le  =>\n    P62\n' in out, out
    # A second source on the same line and an unknown mode are refused.
    graph(image(part, stored_e(part, 14, 2, [(16, 3, 14), (16, 3, 18)])),
          error='multiple ispLSI clock line sources')
    graph(image(part, stored_e(part, 15, 2, [(16, 3, 14)])),
          error='unsupported ispLSI E input mode')
    graph(image(part, stored_e(part, 14, 2, [])), error='unknown ispLSI global clock source')

    # A pad has a pull-up while its fuse on the first row of its GLB is
    # intact, and so does Y0; the reset pin has none. The E die also
    # has a slew fuse per pad, intact for the slow rate.
    y0 = {'1016': (15, 0, 19), '1024': (22, 0, 19), '1032': (30, 0, 19),
          '1048': (46, 0, 19), '1048C': (46, 0, 19), '1016E': (15, 3, 18),
          '1032E': (31, 3, 2), '1048E': (0, 3, 2)}
    for part, pins in CASES.items():
        d, c, r, y = pins
        n, enhanced = int(part[2:4]), 'E' in part
        bits = register(part)
        ports = {p['pin']: p for p in graph(image(part, bits))['ports']}
        assert [ports[p]['termination'] for p in pins] == [2, 2, 0, 2], (part, ports)
        assert ports[y].get('slew') == ('slow' if enhanced else None), (part, ports)
        assert all(ports[p].get('slew') is None for p in (d, c, r)), (part, ports)
        if part in ('1016-60LJ44', '1016E-80LJ44', '1048E-50LQ128'):
            out = text(part, bits)
            assert '%5u   P%u%s input, pull-up\n' % (d, d, ' ' * (15 - len(str(d)))) in out, out
            assert ('output, pull-up, slow slew' if enhanced else 'output, pull-up\n') in out, out
            Path('lsi.jed').write_bytes(image(part, bits))
            hdl = subprocess.check_output([tool, '--equations', '--format=verilog', 'lsi.jed'], text=True)
            assert '  pullup (P%u);\n' % d in hdl and 'pullup (P%u)' % r not in hdl, hdl
            abel = subprocess.check_output([tool, '--equations', '--format=abel',
                                            '--profile=portable', 'lsi.jed'], text=True)
            assert "PLSI property 'PULLUP P%u';" % d in abel, abel
            assert ("PLSI property 'SLOWSLEW P%u';" % y in abel) == enhanced, abel
            assert "'PULLUP P%u'" % r not in abel, abel
            # An undriven input reads its pull-up.
            run = subprocess.check_output(
                [tool, '-e', 'set P%u=Z P%u=1 P%u=0; step; set P%u=1; step' % (d, r, c, c),
                 'lsi.jed'], text=True)
            assert run.splitlines()[-1].endswith('P%u=H' % y), run
        set_bit = setter(part, bits)
        set_bit(n//2 - 1 if enhanced else 7, 0, 13 if enhanced else 11, 0)
        set_bit(0, 0, 4 if enhanced else 8, 0)
        set_bit(*y0[part.split('-')[0]], 0)
        ports = {p['pin']: p for p in graph(image(part, bits))['ports']}
        assert [ports[p]['termination'] for p in pins] == [0, 0, 0, 2 * enhanced], (part, ports)
        assert all(p.get('slew') is None for p in ports.values()), (part, ports)
        if part in ('1016-60LJ44', '1016E-80LJ44', '1048E-50LQ128'):
            Path('lsi.jed').write_bytes(image(part, bits))
            hdl = subprocess.check_output([tool, '--equations', '--format=verilog', 'lsi.jed'], text=True)
            assert 'pullup (P%u)' % d not in hdl, hdl
            abel = subprocess.check_output([tool, '--equations', '--format=abel',
                                            '--profile=portable', 'lsi.jed'], text=True)
            assert "PULLUP P%u'" % d not in abel and 'SLOWSLEW' not in abel, abel
            # Without it the input is unknown.
            run = subprocess.check_output(
                [tool, '-e', 'set P%u=Z P%u=1 P%u=0; step; set P%u=1; step' % (d, r, c, c),
                 'lsi.jed'], text=True)
            assert run.splitlines()[-1].endswith('P%u=X' % y), run

    # The pull-ups of Y1 to Y3 have fuses of their own, here Y3 of the
    # 1032 on an input register, Y2 of the 1032E and Y1 of the 1016 as
    # a clock. While Y1 is the reset pin of the 1016 it has none.
    def term(part, bits, pin):
        return {p['pin']: p for p in graph(image(part, bits))['ports']}[pin]['termination']

    part = '1032-60LJ84'
    cases = [(part, stored32(0, []), 62, (14, 0, 0))]
    part = '1032E-70LJ84'
    cases.append((part, stored_e(part, 14, 2, [(16, 3, 14)]), 63, (15, 3, 5)))
    for part, bits, pin, fuse in cases:
        assert term(part, bits, pin) == 2, part
        setter(part, bits)(*fuse, 0)
        assert term(part, bits, pin) == 0, part
    part = '1016-60LJ44'
    bits = stored(part, 'latch', line=0)
    set_bit = setter(part, bits)
    set_bit(7, 0, 19, 1)
    set_bit(7, 0, 10, 0)
    assert term(part, register(part), 35) == 0
    set_bit(15, 0, 120, 0)
    assert term(part, bits, 35) == 2
    set_bit(8, 0, 10, 0)
    assert term(part, bits, 35) == 0


if __name__ == '__main__':
    executable = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        prev = os.getcwd()
        try:
            os.chdir(tmp)
            check(executable)
        finally:
            os.chdir(prev)
