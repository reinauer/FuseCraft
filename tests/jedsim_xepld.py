# SPDX-License-Identifier: BSD-2-Clause
"""Build fast-block XOR designs directly in XACT programming order."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from jedinspect_xepld import record, words as small_words

# Die, package, output macrocell, input and output positions.
CASES = {
    'xc7318pc44': (18, 1, 28, 42, 39), 'xc7336pc44': (36, 1, 28, 42, 6),
    'xc7354pc44': (54, 2, 28, 42, 8), 'xc7354pc68': (54, 2, 43, 65, 12),
    'xc7354pc84': (54, 2, 53, 81, 14), 'xc7372pc68': (72, 2, 64, 65, 11),
    'xc7372pc84': (72, 2, 79, 80, 13), 'xc73108pc84': (108, 2, 79, 80, 13),
    'xc73108pq160': (108, 2, 11, 13, 44), 'xc73108pg144': (108, 2, 60, 52, 118),
    'xc73108bg225': (108, 2, 60, 52, 118), 'xc7236apc44': (0, 7, 8, 6, 9),
}
GEOMETRY = {0: (128400, 0x778b), 18: (128960, 0x4773), 36: (128960, 0x4773),
            54: (243648, 0x0e38), 72: (260032, 0x500e), 108: (779136, 0xa13c)}


def words(n):
    if n in (18, 36):
        yield from small_words()
        return
    for col in range(48):
        for base in [0, 8, 16, *range(24, 96, 8)]:
            length = 2 if base == 16 else 6 if base == 88 and n == 72 else 5
            yield from range(128*col+base, 128*col+base+length)
        control = [96, 97, 98, 99, 100, 104, 105, 106, 107]
        if n and col in (8, 9):
            control = [96, 97, 105, 106, 107] if n == 54 else []
        if not n and col in (8, 9, 10, 12):
            control = [107] if col == 8 else []
        for offset in control:
            yield 128*col + offset
    if not n:
        for start in [129, 161, 192, 208, 224, 240]:
            for i in range(17 if start < 192 else 9):
                yield from range((start+i)*64+32, (start+i)*64+53)
        return
    for bank in range(3 if n == 108 else 2):
        for block in range(8):
            if bank == 0 and n != 54 and block < 2 or bank and n == 54 and block & 2:
                continue
            for slot in range(9) if block < 4 else [0, 1, 2, 3, 4, 5, 9, 10, 11]:
                row = 128 + 256*bank + block*16 + slot
                yield from range(row*64+32, row*64+56)


def design(part):
    n, mc, *_ = CASES[part]
    small = n in (18, 36)
    lane = {18: 4, 36: 2, 0: 2}.get(n, 1)
    width = {18: 4, 36: 4, 0: 4, 54: 6, 72: 8, 108: 12}[n]
    mask = (1 << width)-1
    data = dict.fromkeys(words(n), 0)
    control = [107, 106, 105, 104, 100, 99, 98, 97, 96]
    for a in data:
        x, offset = divmod(a, 128)
        if a >= 8192:
            if n >= 54 and a % 64 >= 53:
                data[a] = mask-3
        elif offset in control:
            m = control.index(offset)+1
            if small:
                v = {0: 13, 11: 15 if m in (4, 7) else 0, 23: 0 if m in (5, 6)
                     else 15-lane if m == 8 else 15}.get(x, 15 if x >= 12 else 0)
            elif not n:
                v = 15 if 0xf61e01efe000 >> x & 1 else 0
                if x < 8:
                    v = 4 + 2*(m <= 3) + 8*(m <= 2 and x < 5)
                if x == 8 and m == 1:
                    v = 2
                if x == 11:
                    v = {1: 9, 3: 15, 7: 4, 8: 12, 9: 12}.get(m, 0)
                if x == 20 and m == 1:
                    v = 13
            else:
                v = mask if 0xf61e01eff400 >> x & 1 else 3
                if x < 8:
                    v = (63 if x in range(1, 6) else 31 if not x else 15) if n == 54 else (31 if not x else 15)
                if x == 11:
                    v = mask if m in (4, 7) else 15 if m <= 3 else 7 if m >= 8 else 3
                if x == 20:
                    v = mask if m in (1, 4, 6, 7) else 7 if m == 9 and n == 54 else 3
            data[a] = v
        elif n >= 54 and (offset < 24 or n == 72 and offset == 89):
            data[a] = 3
    for col in ([13, 14, 15, 17] if small else [18, 45, 46] if not n else [1, 2, 3, 5]):
        data[128*col + control[mc-1]] ^= lane if n < 54 else 8
    slots = (32, 24) if small else (15, 14) if not n else (33, 34) if part == 'xc7372pc68' else (32, 33)
    for line, slot in enumerate(slots):
        data[(128+slot)*64 + 32 + line] |= lane
    rows = [88, 90, 91, 92, 93] if small else range(24, 29) if not n else range(80, 85)
    # Inverted sum of /A*/B and A*B, unused products disconnected.
    for row, keep in zip(rows, [5, 10, -1, -1, -1] if not n else [-1, 5, 10, -1, -1]):
        for col in range(48):
            if keep >> col & 1:
                data[128*col+row] |= lane
    return data


def image(part, data):
    n = CASES[part][0]
    qf, bias = GEOMETRY[n]
    die = 'XC73' + str(n) if n else 'XC7236A'
    header = die + '-5' + part[len(die):].upper()
    fields = ['\x02\r\n' + header + '\r\nLOGIC*', f'QF{qf}*', 'F1*']
    width = 16 if n == 108 else 8
    fields.extend(f'L{a:05d} ' + f'{v:0{width}b}'[::-1] + '*' for a, v in data.items())
    total = sum(v % 256 + v//256 for v in data.values())
    fields.append('C%04X*\r\n\x03' % ((total-bias) & 65535))
    return '\r\n'.join(fields).encode()


def images():
    for part, (_, _, a, b, y) in CASES.items():
        Path('xe.jed').write_bytes(image(part, design(part)))
        yield part, dict(pins=dict(a=a, b=b, y=y), inputs=['a', 'b'], outputs=['y'], bidir=[],
                         steps=['00', '01', '10', '11'], expect=list('LHHL'))


def control_row(m):
    return 108-m if m <= 4 else 105-m


def product_rows(m, gap):
    base = 96-8*m if m <= 6 else 24+8*(m-7)
    return [base] + [base+k+(m == 1 and gap) for k in range(1, 5)]


class Fast:
    """Cells of fast function blocks over the image of design(part)."""
    def __init__(self, part):
        """The XC7336 image without its pad-to-pad cell FB3_1 on pin 6."""
        self.part, self.data = part, design(part)
        for a in self.data:
            col, row = divmod(a, 128)
            if a < 8192 and (row in (88, 90, 91, 92, 93) or row == 107 and col in (13, 14, 15, 17)):
                self.data[a] ^= self.data[a] & 2 if row < 96 else 2
            elif a in ((128+32)*64 + 32, (128+24)*64 + 33):
                self.data[a] &= ~2
        small = CASES[part][0] in (18, 36)
        self.blocks = {1: (0, 0), 2: (2, 2), 3: (1, 1), 4: (3, 3)} if small else {1: (0, 3), 2: (1, 2)}
        self.column, self.gap = (12, True) if small else (0, CASES[part][0] == 72)
        self.lines = {}

    def put(self, a, lane, on):
        assert a in self.data, a
        self.data[a] = self.data[a] | 1 << lane if on else self.data[a] & ~(1 << lane)

    def line(self, b, slot):
        """The UIM line of block b that reads slot."""
        used = self.lines.setdefault(b, {})
        if slot not in used:
            used[slot] = len(used)
            self.put((128+slot)*64 + 32 + used[slot], self.blocks[b][0], 1)
        return used[slot]

    def cell(self, b, m, clear, products):
        """Clear control bits; products: five lists of (slot, negated), None
        disconnected. A slot 'L<n>' is line n of the block itself."""
        lane, control = self.blocks[b]
        for bit in clear:
            self.put(128*(self.column+bit) + control_row(m), control, 0)
        for row, lits in zip(product_rows(m, self.gap), products):
            cols = range(48) if lits is None else [
                2*(int(s[1:]) if isinstance(s, str) else self.line(b, s)) + (not neg)
                for s, neg in lits]
            for col in cols:
                self.put(128*col + row, self.blocks[b][0], 1)


def fast(tool):
    """Registers, output enables, XOR and both feedback polarities."""
    f = Fast('xc7336pc44')
    A, B, R15, R17 = 32, 24, 65, 67   # pins 28 and 42, cells FB1_5 and FB1_7
    # Control bits are set when idle: buried, registered on clock 1,
    # inverted, first product presetting. Clearing selects otherwise.
    # FB1_5, pin 12: D flip-flop on clock 0 (pin 5), reset by /B.
    f.cell(1, 5, [1, 3, 5, 7, 8], [[(B, True)], [(A, False)], None, None, None])
    # FB1_6, pin 13: inverted A XOR B under FOE0 (pin 39).
    f.cell(1, 6, [0, 2, 3, 5, 6], [[(A, False)], [(B, False)], None, None, None])
    # FB1_7, buried: A * B, read inverted by its own block.
    f.cell(1, 7, [2, 3, 4, 5, 7], [None, [(A, False), (B, False)], None, None, None])
    # FB1_8, pin 15: the local feedback of FB1_7, or A.
    f.cell(1, 8, [1, 2, 3, 5, 7], [None, [(R17, False)], [(A, False)], None, None])
    # FB4_2, pin 26: register FB1_5 through the UIM, clock 1 (pin 6), preset by B.
    f.cell(4, 2, [1, 5, 7], [[(B, False)], [(R15, True)], None, None, None])
    Path('xe.jed').write_bytes(image(f.part, f.data))
    p = subprocess.run([tool, '--equations', '--format=json', 'xe.jed'], text=True,
                       capture_output=True, timeout=15)
    assert not p.returncode, p.stderr
    got = {}
    for q in json.loads(p.stdout)['equations']:
        text = ' $ '.join(' + '.join(' '.join(t['literals']) for t in g) for g in q['groups'])
        got[q['signal'] + ('.' + q['ext'] if q['ext'] else '')] = (
            '!(%s)' % text if q['negated'] else text)
    want = {'P12.d': 'P28', 'P12.ck': 'P5', 'P12.ar': '!P42',
            'FB1_6': '!(P42 $ P28)', 'P13': 'FB1_6', 'P13.oe': 'P39',
            'FB1_7': 'P28 P42', 'P15': '!FB1_7 + P28',
            'P26.d': '!P12', 'P26.ck': 'P6', 'P26.ap': 'P42'}
    assert got == want, got
    for fmt in ('verilog', 'vhdl'):
        p = subprocess.run([tool, '--equations', '--format=' + fmt, 'xe.jed'], text=True,
                           capture_output=True, timeout=15)
        assert not p.returncode and 'P26' in p.stdout, p.stderr
    # Feedback of an unused cell and an unverified local feedback.
    for clear, err in [([2, 3, 4, 5], None), ([2, 3, 5], 'local feedback'), ([], 'unused cell')]:
        g = Fast('xc7336pc44')
        if clear:
            g.cell(1, 7, clear, [None, [(A, False)], None, None, None])
        g.cell(1, 8, [1, 2, 3, 5], [None, [(R17, False)], None, None, None])
        Path('xe.jed').write_bytes(image(g.part, g.data))
        p = subprocess.run([tool, '--equations', 'xe.jed'], text=True, capture_output=True,
                           timeout=15)
        assert (p.returncode == 0) == (err is None) and (err or 'P15') in (p.stderr or p.stdout), p.stderr


def equations(tool, f):
    Path('xe.jed').write_bytes(image(f.part, f.data))
    p = subprocess.run([tool, '--equations', '--format=json', 'xe.jed'], text=True,
                       capture_output=True, timeout=15)
    if p.returncode:
        return p.stderr
    got = {}
    for q in json.loads(p.stdout)['equations']:
        text = ' $ '.join(' + '.join(' '.join(t['literals']) for t in g) for g in q['groups'])
        got[q['signal'] + ('.' + q['ext'] if q['ext'] else '')] = (
            '!(%s)' % text if q['negated'] else text)
    return got


def fast_inputs(tool):
    """Lines 12 to 23 of a fast block read FastInput pins when selected."""
    # XC7336: bit 10 of cell m selects line 11 + m, bit 11 of cells 1 to 3
    # line 20 + m. FB1_5, pin 12: pin 28 (line 12) and not pin 18 (line 21).
    f = Fast('xc7336pc44')
    f.cell(1, 1, [10, 11], [])
    f.cell(1, 5, [1, 2, 3, 5, 7], [None, [('L12', False), ('L21', True)], None, None, None])
    assert equations(tool, f) == {'P12': '!P18 P28'}, equations(tool, f)
    # The wider dies select lines 12 to 20 with bit 7; their outputs are
    # inverted. The XOR cell FB1_2 of the XC73108 PQ160 (pin 44) reads
    # pins 11 (line 12) and not 30 (line 23) instead of its UIM lines.
    f = Fast.__new__(Fast)
    f.part, f.data = 'xc73108pq160', design('xc73108pq160')
    f.blocks, f.column, f.gap = {1: (0, 3)}, 0, False
    for k, row in enumerate(product_rows(2, False)):
        for col in range(48):
            f.put(128*col + row, 0, k != 1 or col in (2*12 + 1, 2*23))
    f.cell(1, 1, [7], [])
    f.cell(1, 3, [11], [])
    assert equations(tool, f) == {'P44': '!(P11 !P30)'}, equations(tool, f)
    # Pin 1 stays master reset in every fit; a line also fed by the UIM.
    f = Fast('xc7336pc44')
    f.cell(1, 5, [1, 2, 3, 5, 7, 10], [None, [('L16', False)], None, None, None])
    assert 'unverified XEPLD fast input' in equations(tool, f)
    f = Fast('xc7336pc44')
    f.put((128 + 32)*64 + 32 + 12, 0, 1)
    f.cell(1, 1, [10], [])
    f.cell(1, 5, [1, 2, 3, 5, 7], [None, [('L12', False)], None, None, None])
    assert 'interconnect' in equations(tool, f)


def exports(tool):
    """A register whose own XOR product is disconnected lends its sum to
    the next cell; XACT 6 leaves such a register on a constant input."""
    A = 32   # pin 28
    f = Fast('xc7336pc44')
    f.cell(1, 5, [1, 3, 5, 6], [None, [(A, False)], None, None, None])
    assert 'unsupported XEPLD product export' in equations(tool, f), equations(tool, f)
    # With its XOR product connected the same cell is a plain register.
    f = Fast('xc7336pc44')
    f.cell(1, 5, [1, 3, 5, 6], [[(A, False)], None, None, None, None])
    assert equations(tool, f).get('P12.d'), equations(tool, f)


def signature(tool):
    """XACT 6.0.1 writes up to eight signature bytes, one per cell."""
    eight = {m: range(8) for m in (5, 6, 7, 8)}
    for part, lane, cells in (('xc7336pc44', 1, eight), ('xc73108pq160', 5, eight),
                              ('xc7354pc44', 5, {5: (0, 6, 7, 11), 6: (6, 7, 11), 8: (8, 9)})):
        d = design(part)
        Path('xe.jed').write_bytes(image(part, d))
        want = subprocess.run([tool, '--equations', 'xe.jed'], text=True, capture_output=True,
                              timeout=15)
        assert not want.returncode, want.stderr
        for m, cols in cells.items():
            for col in cols:
                d[128*col + control_row(m)] ^= 1 << lane
        Path('xe.jed').write_bytes(image(part, d))
        got = subprocess.run([tool, '--equations', 'xe.jed'], text=True, capture_output=True,
                             timeout=15)
        assert got.stdout == want.stdout, (part, got.stderr)


def check(tool):
    def run(*opts, error=None):
        p = subprocess.run([tool, '--equations', '--format=graph-json', *opts, 'xe.jed'],
                           text=True, capture_output=True, timeout=15)
        if error:
            assert p.returncode == 2 and error in p.stderr and not p.stdout, (part, p.stderr)
            return
        assert not p.returncode, (part, p.stderr)
        return json.loads(p.stdout)

    for part, meta in images():
        g = run('--strict')
        assert g == run('-d', part) and g['device'] == part and not g['storage']
        assert {p['pin'] for p in g['ports']} == set(meta['pins'].values())
        if part.endswith(('pg144', 'bg225')):
            assert {p['ball'] for p in g['ports']} == {'F3', 'E1', 'P4'}
        run('-d', 'xc7318pc44' if part != 'xc7318pc44' else 'xc7336pc44', error='MAKEJED')
        if part == 'xc7336pc44':
            raw = [record(65535, b'\x0e'), record(65534, b'\x04')]
            raw.extend(record(a, bytes([v])) for a, v in design(part).items())
            raw.append(record(0, b'', 1))
            Path('xe.jed').write_bytes(''.join(raw).encode())
            assert g == run('-d', part)
            run('-d', 'xc7354pc44', error='MAKEPRG')
            run(error='JEDEC')
        # Lane 3 is the fourth fast block of the XC7336.
        inactive = 'inactive cell' if part == 'xc7336pc44' else 'block'
        for addr, err in [(97, 'configuration'), (56, inactive)]:
            d = design(part)
            d[addr] ^= 8
            Path('xe.jed').write_bytes(image(part, d))
            run(error=err)


if __name__ == '__main__':
    tool = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        previous = os.getcwd()
        try:
            os.chdir(tmp)
            check(tool)
            fast(tool)
            fast_inputs(tool)
            exports(tool)
            signature(tool)
        finally:
            os.chdir(previous)
