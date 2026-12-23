#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""MMI MegaPAL (PAL32R16, PAL64R32) fuse maps against an independent model.

MMI 1986 PAL/PLE Handbook, pp. 2-4 and 2-119 to 2-125: each output pair
shares sixteen product terms; each term has two steering fuses, one per
OR gate. The sum passes a polarity XOR ("the unprogrammed state is
active low") into a D flip-flop. A fuse per bank of eight selects D
(bypassed) or Q for the inverting output buffer; the array reads Q-bar,
and bypassing a bank "eliminates the feedback lines". Each bank has a
clock, an active-low output enable and an active-low preload pin (/PL);
the 64R32 adds an active-low reset (/PS) per bank.

The JEDEC addresses are the catalog's, which WinCUPL also writes: rows of
64 (128) fuses, sixteen per output pair; polarity fuses from 8192 (32768),
two per pair; two steering fuses per term from 8208 (32800), the lower one
for the first pin of the pair listed below; and one bypass fuse per bank,
8464-8465 (33312-33315), blown for a bypassed bank.

Assumptions checked here (doc/device-implementation.md, "MMI MegaPAL"):
A1 a term reading the feedback column of a bypassed output is unknown
   unless another literal makes it false;
A2 /PL low loads the registers of a bank whose outputs are disabled from
   the levels driven onto its pins, wins over the clock and holds after
   /PL rises; an enabled bank keeps its registers;
A3 /PS low holds the registers of its bank low and wins over /PL;
A4 a term with both steering fuses intact feeds both sums of its pair,
   one with both blown feeds neither;
A5 registers start low, so every output starts high.
Compiled designs on every device follow the same rules in ABS simulation
(csim without -f), which WinCUPL did not: it started the registers
unknown and loaded every register from its output column while /PL was
low.
p64r32pga maps whose live terms read inputs 29-32 are refused: the
catalog gives those columns the PGA pins of inputs 25-28.
"""
import copy
import itertools
import os
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'tools'))
from devlang import binary, catalog  # noqa: E402
from devlang.compare import images  # noqa: E402


def p64_columns(first_inputs, outputs_low, outputs_high, last_inputs):
    """Inputs and feedback alternate; the PGA has no pins for 29-32."""
    inputs = first_inputs + last_inputs
    feedback = outputs_low + outputs_high
    return [p for pair in zip(inputs, feedback) for p in pair]


DEVICES = {
    'p32r16': dict(
        pins=40, rows=128, width=64, polarity=8192, steering=8208,
        columns=[11, 17, 12, 18, 13, 19, 14, 20, 26, 21, 27, 22, 28, 23, 29, 24,
                 31, 37, 32, 38, 33, 39, 34, 40, 6, 1, 7, 2, 8, 3, 9, 4],
        # Output pairs in row order; the first of each takes the lower
        # polarity and steering fuse.
        pairs=[(4, 3), (2, 1), (40, 39), (38, 37), (24, 23), (22, 21), (20, 19), (18, 17)],
        # bypass fuse, clock, /OE, /PL, /PS (0: none)
        banks=[(8464, 36, 5, 35, 0), (8465, 16, 25, 15, 0)]),
    'p32r16lcc': dict(
        pins=44, rows=128, width=64, polarity=8192, steering=8208,
        columns=[12, 19, 13, 20, 14, 21, 15, 22, 29, 23, 30, 24, 31, 25, 32, 26,
                 34, 41, 35, 42, 36, 43, 37, 44, 7, 1, 8, 2, 9, 3, 10, 4],
        pairs=[(4, 3), (2, 1), (44, 43), (42, 41), (26, 25), (24, 23), (22, 21), (20, 19)],
        banks=[(8464, 40, 5, 38, 0), (8465, 18, 27, 16, 0)]),
    'p64r32': dict(
        pins=84, rows=256, width=128, polarity=32768, steering=32800,
        columns=p64_columns([1, 2, 3, 4, 5, 6, 7, 8, 35, 36, 37, 38, 39, 40, 41, 42],
                            list(range(14, 30)), list(range(56, 72)),
                            [43, 44, 45, 46, 47, 48, 49, 50, 77, 78, 79, 80, 81, 82, 83, 84]),
        pairs=[(14 + 2 * i, 15 + 2 * i) for i in range(8)] + [(56 + 2 * i, 57 + 2 * i) for i in range(8)],
        banks=[(33312, 12, 13, 9, 10), (33313, 31, 30, 34, 33),
               (33314, 54, 55, 51, 52), (33315, 73, 72, 76, 75)]),
    'p64r32pga': dict(
        pins=88, rows=256, width=128, polarity=32768, steering=32800,
        columns=p64_columns([1, 2, 3, 4, 5, 6, 7, 8, 37, 38, 39, 40, 41, 42, 43, 44],
                            list(range(15, 31)), list(range(59, 75)),
                            [45, 46, 47, 48, 49, 50, 51, 52, 81, 82, 83, 84, 0, 0, 0, 0]),
        pairs=[(15 + 2 * i, 16 + 2 * i) for i in range(8)] + [(59 + 2 * i, 60 + 2 * i) for i in range(8)],
        banks=[(33312, 13, 14, 9, 10), (33313, 32, 31, 36, 35),
               (33314, 57, 58, 53, 54), (33315, 76, 75, 80, 79)]),
}
X = None


class Device:
    def __init__(self, name):
        self.name = name
        self.__dict__.update(DEVICES[name])
        self.fuses = self.steering + 2 * self.rows + len(self.banks)
        self.outputs = [p for pair in self.pairs for p in pair]
        self.bank_of = {p: g // 4 for g, pair in enumerate(self.pairs) for p in pair}
        self.inputs = [p for p in self.columns if p and p not in self.bank_of]

    def place(self, pin):
        for g, pair in enumerate(self.pairs):
            if pin in pair:
                return g, pair.index(pin)
        raise KeyError(pin)

    def column(self, pin):
        return self.columns.index(pin)

    def bank_pins(self, bank):
        return [p for p in self.outputs if self.bank_of[p] == bank]

    def kill(self, bits, row):
        """A false term: both literals of the first column connected."""
        first = row * self.width
        bits[first:first + self.width] = [1] * self.width
        bits[first] = bits[first + 1] = 0

    def erased(self):
        """Every term false, steered to both outputs, active low,
        registered: all sums are 0."""
        bits = [0] * self.fuses
        for r in range(self.rows):
            self.kill(bits, r)
        return bits

    def row(self, bits, row, *literals, route=(0, 1)):
        """Literals are (column, phase), phase 1 the complement; route
        lists the pair members whose sums take the term."""
        first = row * self.width
        bits[first:first + self.width] = [1] * self.width
        for column, phase in literals:
            bits[first + 2 * column + phase] = 0
        for k in (0, 1):
            bits[self.steering + 2 * row + k] = 0 if k in route else 1

    def term(self, bits, pin, slot, *literals, route=None):
        """A term in product slot (0-15) of pin's pair, for pin only."""
        g, k = self.place(pin)
        self.row(bits, 16 * g + slot, *literals, route=(k,) if route is None else route)

    def set_polarity(self, bits, pin, high):
        g, k = self.place(pin)
        bits[self.polarity + 2 * g + k] = int(high)

    def bypass(self, bits, bank, on=True):
        bits[self.banks[bank][0]] = int(on)

    def jed(self, bits, pins=None):
        return (f'\x02Device {self.name}\n*QF{len(bits)}*QP{pins or self.pins}*L0 ' +
                ''.join(map(str, bits)) + '*\x030000\n')


def NOT(v):
    return X if v is X else 1 - v


class Model:
    """The data-sheet circuit with assumptions A1-A5, from raw fuses."""

    def __init__(self, dev, bits):
        self.dev, self.bits = dev, bits
        self.q = {p: 0 for p in dev.outputs}                    # A5

    def bypassed(self, pin):
        return self.bits[self.dev.banks[self.dev.bank_of[pin]][0]] == 1

    def level(self, pin, inputs):
        if pin in self.dev.bank_of:
            # Q-bar, which is the level of the registered pin; none in a
            # bypassed bank (A1).
            return X if self.bypassed(pin) else NOT(self.q[pin])
        return inputs.get(pin, 0)

    def product(self, row, inputs):
        first = row * self.dev.width
        unknown = False
        for c, pin in enumerate(self.dev.columns):
            true, comp = self.bits[first + 2 * c], self.bits[first + 2 * c + 1]
            if true and comp:
                continue
            if not true and not comp:
                return 0
            value = self.level(pin, inputs)
            if value is X:
                unknown = True
            elif value != (0 if true else 1):
                return 0
        return X if unknown else 1

    def data(self, pin, inputs):
        g, k = self.dev.place(pin)
        total = 0
        for r in range(16 * g, 16 * g + 16):
            if self.bits[self.dev.steering + 2 * r + k]:
                continue                                        # A4
            v = self.product(r, inputs)
            if v == 1:
                total = 1
            elif v is X:
                total = X if total == 0 else total
        if total is X:
            return X
        return total ^ self.bits[self.dev.polarity + 2 * g + k]

    def outputs(self, inputs, oe):
        out = {}
        for p in self.dev.outputs:
            if oe.get(self.dev.banks[self.dev.bank_of[p]][2], 0):
                out[p] = 'Z'
                continue
            v = NOT(self.data(p, inputs) if self.bypassed(p) else self.q[p])
            out[p] = 'X' if v is X else 'LH'[v]
        return out

    def step(self, inputs, clocks=(), oe=None, pl=None, ps=None, drive=None):
        oe, pl, ps, drive = oe or {}, pl or {}, ps or {}, drive or {}
        # A3: /PS is asynchronous, so the terms already read the reset
        # registers at the clock edge.
        for p in self.dev.outputs:
            reset = self.dev.banks[self.dev.bank_of[p]][4]
            if reset and ps.get(reset, 1) == 0:
                self.q[p] = 0
        data = {p: self.data(p, inputs) for p in self.dev.outputs}
        for p in self.dev.outputs:
            if self.bypassed(p):
                continue
            _, clock, enable, preload, reset = self.dev.banks[self.dev.bank_of[p]]
            state = data[p] if clock in clocks else self.q[p]
            if pl.get(preload, 1) == 0 and oe.get(enable, 0) == 1:     # A2
                state = NOT(drive.get(p, X))
            level = ps.get(reset, 1) if reset else 1
            if level == 0:                                              # A3
                state = 0
            elif level is X and state != 0:
                state = X
            self.q[p] = state
        return self.outputs(inputs, oe)


class Runner:
    def __init__(self, bindir, work):
        self.bindir, self.work = bindir, work
        library = bindir.parent / 'share/fusecraft/fusecraft.dl'
        self.env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
        self.env.pop('LIBCUPL', None)
        self.checks = self.maps = 0

    def run(self, tool, args, expected=0):
        exe = self.bindir / (tool + ('.exe' if os.name == 'nt' else ''))
        p = subprocess.run([str(exe), *map(str, args)], cwd=self.work, env=self.env,
                           capture_output=True, text=True, timeout=600)
        self.checks += 1
        assert p.returncode == expected, (tool, args, p.returncode, p.stdout[-3000:], p.stderr[-2000:])
        return p.stdout + p.stderr

    def simulate(self, dev, bits, steps, controls=True):
        """Run csim -f on vectors from the model and require that a wrong
        expectation is reported. Each step is (inputs, model keywords);
        returns the model's outputs per step. Outputs driven for preload
        hold their driven level in the vector."""
        model = Model(dev, bits)
        clocks = [b[1] for b in dev.banks]
        enables = [b[2] for b in dev.banks]
        preloads = [b[3] for b in dev.banks] if controls else []
        resets = [b[4] for b in dev.banks if b[4]] if controls else []
        order = dev.inputs + clocks + enables + preloads + resets + dev.outputs
        lines, results = [], []
        for step in steps:
            inputs, kw = step[0], step[1] if len(step) > 1 else {}
            out = model.step(inputs, **kw)
            results.append(out)
            levels = {**{p: inputs.get(p, 0) for p in dev.inputs},
                      **{c: 'C' if c in kw.get('clocks', ()) else 0 for c in clocks},
                      **{e: kw.get('oe', {}).get(e, 0) for e in enables},
                      **{p: kw.get('pl', {}).get(p, 1) for p in preloads},
                      **{p: kw.get('ps', {}).get(p, 1) for p in resets},
                      **out, **kw.get('drive', {})}
            lines.append(''.join('X' if levels[p] is X else str(levels[p]) for p in order))
        (self.work / 'm.jed').write_text(dev.jed(bits))
        header = 'ORDER: ' + ', '.join(f'P{p}' for p in order) + ';\nVECTORS:\n'
        (self.work / 'm.si').write_text(header + '\n'.join(lines) + '\n')
        self.run('csim', ['-f', dev.name, 'm'])
        # Flip the last checked output level.
        first = len(order) - len(dev.outputs)
        for i in range(len(lines) - 1, -1, -1):
            spots = [j for j in range(first, len(order)) if lines[i][j] in 'HL']
            if spots:
                j = spots[-1]
                wrong = lines.copy()
                wrong[i] = lines[i][:j] + 'LH'[lines[i][j] == 'L'] + lines[i][j + 1:]
                (self.work / 'm.si').write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in self.run('csim', ['-f', dev.name, 'm'], 1)
                break
        self.maps += 1
        return results


def input_vectors(dev, rnd):
    """All low, all high, every input alone high and alone low, random."""
    ins = dev.inputs
    vectors = [{p: 0 for p in ins}, {p: 1 for p in ins}]
    for p in ins:
        vectors.append({q: int(q == p) for q in ins})
        vectors.append({q: int(q != p) for q in ins})
    return vectors + [{p: rnd.randint(0, 1) for p in ins} for _ in range(4)]


def check_rows(r, dev, rnd):
    """Every row, steering choice, input column and phase, with all banks
    bypassed so the outputs follow the sums."""
    columns = [c for c, p in enumerate(dev.columns) if p in dev.inputs]
    literal = itertools.cycle([(c, phase) for phase in (0, 1) for c in columns])
    routes = itertools.cycle([(0,), (1,), (0, 1), ()])
    vectors = [(v,) for v in input_vectors(dev, rnd)]
    for k in range(16):
        bits = dev.erased()
        for b in range(len(dev.banks)):
            dev.bypass(bits, b)
        for g in range(len(dev.pairs)):
            dev.row(bits, 16 * g + k, next(literal), route=next(routes))
            dev.row(bits, 16 * g + (k + 5) % 16, next(literal), next(literal), route=next(routes))
        for p in dev.outputs:
            dev.set_polarity(bits, p, rnd.randint(0, 1))
        r.simulate(dev, bits, vectors, controls=False)


def check_feedback(r, dev, rnd):
    """Registers load D on their own bank clock; the array reads their
    pin level, also while the outputs are disabled."""
    nb = len(dev.banks)
    for src in range(nb):
        dst = (src + 1) % nb
        bits = dev.erased()
        for b in range(nb):
            dev.bypass(bits, b, b != src)
        sources, targets = dev.bank_pins(src), dev.bank_pins(dst)
        for i, p in enumerate(sources):
            dev.term(bits, p, 3, (dev.column(dev.inputs[i]), i & 1))
            dev.set_polarity(bits, p, rnd.randint(0, 1))
        for i, p in enumerate(targets):
            dev.term(bits, p, 7, (dev.column(sources[i]), (i >> 1) & 1))
            dev.set_polarity(bits, p, rnd.randint(0, 1))
        clock, other = dev.banks[src][1], dev.banks[dst][1]
        steps = [({},)]
        for _ in range(6):
            v = {p: rnd.randint(0, 1) for p in dev.inputs}
            steps.append((v, dict(clocks=(clock,))))
            steps.append(({p: rnd.randint(0, 1) for p in dev.inputs}, dict(clocks=(other,))))
            steps.append((v, dict(oe={dev.banks[src][2]: 1})))
        r.simulate(dev, bits, steps)


def check_assumptions(r, dev):
    a, b = dev.inputs[0], dev.inputs[1]
    ca, cb = dev.column(a), dev.column(b)
    lo, hi = dev.pairs[0]
    # A4: both steering fuses intact feed both sums; both blown, none.
    bits = dev.erased()
    for i in range(len(dev.banks)):
        dev.bypass(bits, i)
    dev.row(bits, 1, (ca, 0), route=(0, 1))
    dev.row(bits, 2, (cb, 0), route=())
    dev.set_polarity(bits, lo, 1)
    dev.set_polarity(bits, hi, 1)
    out = r.simulate(dev, bits, [({a: 0, b: 1},), ({a: 1, b: 0},), ({a: 1, b: 1},)])
    assert [(o[lo], o[hi]) for o in out] == [('L', 'L'), ('H', 'H'), ('H', 'H')], out
    # A1: a term reading the feedback of a bypassed output is unknown
    # unless another literal makes it false.
    fb = dev.column(lo)
    bits = dev.erased()
    dev.bypass(bits, 0)
    dev.row(bits, 1, (fb, 0), route=(1,))
    dev.row(bits, 2, (ca, 0), route=(0,))
    out = r.simulate(dev, bits, [({a: 1},), ({a: 0},)])
    assert [o[hi] for o in out] == ['X', 'X'] and out[0][lo] == 'L', out
    bits = dev.erased()
    dev.bypass(bits, 0)
    dev.row(bits, 1, (fb, 1), (cb, 0), route=(1,))
    out = r.simulate(dev, bits, [({b: 0},), ({b: 1},)])
    assert [o[hi] for o in out] == ['H', 'X'], out
    # A5: registers start low, so every output starts high in either
    # polarity; a clock loads its own bank only.
    ck0, oe0, pl0, ps0 = dev.banks[0][1:]
    ck1, oe1, pl1, ps1 = dev.banks[1][1:]
    bits = dev.erased()
    for p in dev.outputs[::3]:
        dev.set_polarity(bits, p, 1)
    dev.set_polarity(bits, lo, 0)
    dev.term(bits, lo, 4, (ca, 0))
    out = r.simulate(dev, bits, [({a: 1},), ({a: 1}, dict(clocks=(ck1,))),
                                 ({a: 1}, dict(clocks=(ck0,))), ({a: 0},)])
    assert set(out[0].values()) == {'H'} and out[2][lo] == 'L', out
    # A2: /PL loads a disabled bank from its pins; an enabled bank and
    # the other banks keep their registers; preload wins over the clock
    # and holds after /PL rises; an undriven pin loads an unknown level.
    bits = dev.erased()
    dev.term(bits, lo, 4, (ca, 0))
    bank0, bank1 = dev.bank_pins(0), dev.bank_pins(1)
    pattern = {p: i & 1 for i, p in enumerate(bank0)}
    inverse = {p: 1 - v for p, v in pattern.items()}
    shown = {p: 'LH'[v] for p, v in pattern.items()}
    steps = [
        ({a: 0}, dict(oe={oe0: 1}, pl={pl0: 0}, drive=pattern)),
        ({a: 0},),
        ({a: 0}, dict(oe={oe1: 0}, pl={pl1: 0})),
        ({a: 0},),
        ({a: 0}, dict(oe={oe0: 1, oe1: 1}, pl={pl1: 0},
                      drive={**inverse, **{p: 0 for p in bank1}})),
        ({a: 0},),
        ({a: 1}, dict(clocks=(ck0,), oe={oe0: 1}, pl={pl0: 0}, drive=inverse)),
        ({a: 1},),
        ({a: 1}, dict(clocks=(ck0,))),
        ({a: 1}, dict(oe={oe0: 1}, pl={pl0: 0}, drive={p: v for p, v in pattern.items() if p != lo})),
        ({a: 1},),
    ]
    out = r.simulate(dev, bits, steps)
    assert all(out[i][p] == shown[p] for i in (1, 3, 5) for p in bank0), out
    assert all(out[5][p] == 'L' for p in bank1), out
    assert all(out[7][p] != shown[p] for p in bank0) and out[8][lo] == 'L', out
    assert out[10][lo] == 'X' and all(out[10][p] == shown[p] for p in bank0 if p != lo), out
    if not ps0:
        return
    # A3 (64R32): /PS holds its bank low, wins over the clock and /PL;
    # an unknown /PS leaves only low registers defined.
    steps = [
        ({a: 0}, dict(oe={oe0: 1}, pl={pl0: 0}, drive=pattern)),
        ({a: 0}, dict(ps={ps1: 0})),
        ({a: 0}, dict(ps={ps0: 0})),
        ({a: 0}, dict(oe={oe0: 1}, pl={pl0: 0}, drive=pattern)),
        ({a: 0}, dict(oe={oe0: 1}, pl={pl0: 0}, ps={ps0: 0}, drive=pattern)),
        ({a: 0},),
        ({a: 1}, dict(clocks=(ck0,), ps={ps0: 0})),
        ({a: 1},),
        ({a: 0}, dict(oe={oe0: 1}, pl={pl0: 0}, drive=pattern)),
        ({a: 0}, dict(ps={ps0: X})),
        ({a: 0},),
    ]
    out = r.simulate(dev, bits, steps)
    assert all(out[1][p] == shown[p] for p in bank0), out
    assert all(out[i][p] == 'H' for i in (2, 5, 7) for p in bank0), out
    assert all(out[10][p] == ('H' if pattern[p] else 'X') for p in bank0), out


def check_pga(r):
    """Columns 112-126 of p64r32pga have no documented pins."""
    dev = Device('p64r32pga')
    for column in range(56, 64, 2):
        for phase in (0, 1):
            bits = dev.erased()
            dev.row(bits, 3, (column, phase), route=(0,))
            (r.work / 'm.jed').write_text(dev.jed(bits))
            (r.work / 'm.si').write_text('ORDER: P1, P15;\nVECTORS:\n0*\n')
            text = r.run('csim', ['-f', dev.name, 'm'], 1)
            assert 'inputs 29-32' in text and 'not documented' in text, text
            text = r.run('jedcompare', ['m.jed', 'm.jed'], 2)
            assert 'inputs 29-32' in text, text
    # False terms may connect them; then they are not read.
    bits = dev.erased()
    dev.row(bits, 3, (56, 0), (56, 1), route=(0,))
    dev.row(bits, 4, (0, 0), route=(0,))
    out = r.simulate(dev, bits, [({1: 0},), ({1: 1},), ({1: 0}, dict(clocks=(13,))),
                                 ({1: 1}, dict(clocks=(13,)))])
    assert out[2][15] == 'H' and out[3][15] == 'L', out


def read_jed(dev, path):
    bits = [0] * dev.fuses
    for field in path.read_text().split('*'):
        field = field.strip()
        if field.startswith('L'):
            address, data = field[1:].split(None, 1)
            data = ''.join(data.split())
            bits[int(address):int(address) + len(data)] = map(int, data)
    return bits


def check_compiled(r, name, clk, a, b, c, y, q, oe_y, oe_q):
    """A compiled design through ABS and JEDEC simulation, the expected
    values from its equations; its map through the independent model and
    jedcompare against itself."""
    dev = Device(name)
    (r.work / 'd.pld').write_text(
        'Name d; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\n'
        f'Device {name};\npin {clk}=clk; pin {a}=a; pin {b}=b; pin {c}=c; pin {y}=y; pin {q}=!q;\n'
        f'pin {oe_y}=oey; pin {oe_q}=oeq;\n'
        'y = a & !b # c & q;\nq.d = a & !q # b & c;\n')
    r.run('cupl', ['-jax', 'd'])
    rnd = random.Random(name)
    # Both simulations start the register low (A5): q, declared active
    # low, reads 0 until the first clock.
    steps = [(rnd.randint(0, 1), rnd.randint(0, 1), rnd.randint(0, 1)) for _ in range(25)]
    rows, qv = [], 0
    bits = read_jed(dev, r.work / 'd.jed')
    model = Model(dev, bits)
    for i, (av, bv, cv) in enumerate(steps):
        clock = i > 0 and rnd.randint(0, 1)
        if clock:
            qv = (av & (1 - qv)) | (bv & cv)
        yv = (av & (1 - bv)) | (cv & qv)
        rows.append(f'{"C" if clock else 0}{av}{bv}{cv}00{"LH"[yv]}{"LH"[qv]}')
        out = model.step({a: av, b: bv, c: cv}, clocks=(clk,) if clock else ())
        # Test values are logical: q is declared active low.
        assert out[y] == 'LH'[yv] and out[q] == 'LH'[1 - qv], (name, i, out[y], out[q])
    (r.work / 'd.si').write_text(
        'Name d; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\n'
        f'Device {name};\nORDER: clk, a, b, c, oey, oeq, y, q;\nVECTORS:\n' + '\n'.join(rows) + '\n')
    r.run('csim', [name, 'd'])
    r.run('csim', ['-f', name, 'd'])
    if dev.rows == 128:
        assert 'Equivalent' in r.run('jedcompare', ['--sequential', 'd.jed', 'd.jed'])
    else:
        # The 64R32's clocks, enables and resets make too many states for a
        # proof here; sample instead.
        r.run('jedcompare', ['--sequential', '--sample', 20, 'd.jed', 'd.jed'], 3)


def check_compiled_banks(r, name):
    """A compiled design with registers in every bank, through ABS and
    JEDEC simulation of the same vectors, which the independent model of
    its map predicts: power-up (A5), clocks, output enables, /PL (A2)
    and /PS (A3), with active-high and active-low names."""
    dev = Device(name)
    rnd = random.Random('banks-' + name)
    nb = len(dev.banks)
    ins = dev.inputs[:6]
    # Two registers per bank, one active low, from different pairs.
    regs = [(dev.bank_pins(b)[0], dev.bank_pins(b)[3]) for b in range(nb)]
    low = {q for _, q in regs}
    names = {p: f'i{k}' for k, p in enumerate(ins)}
    for b, (p, q) in enumerate(regs):
        names[p], names[q] = f'p{b}', f'q{b}'
    controls = []
    for b, (_, clock, enable, preload, reset) in enumerate(dev.banks):
        names[clock], names[enable], names[preload] = f'ck{b}', f'oe{b}', f'pl{b}'
        controls += [clock, enable, preload]
        if reset:
            names[reset] = f'ps{b}'
            controls.append(reset)
    # Preload pins alternate in polarity; their vector values are logical.
    inverted = low | {dev.banks[b][3] for b in range(1, nb, 2)}
    equations = []
    for b, (p, q) in enumerate(regs):
        nxt = regs[(b + 1) % nb][0]
        x, y, z = names[ins[b % 6]], names[ins[(b + 1) % 6]], names[ins[(b + 2) % 6]]
        equations.append(f'p{b}.d = {x} & !q{b} # {y} & {names[nxt]};')
        equations.append(f'q{b}.d = {z} # p{b} & !{x};')
    pins = '\n'.join(f'pin {p}={"!" if p in inverted else ""}{n};' for p, n in sorted(names.items()))
    (r.work / 'b.pld').write_text(
        'Name b; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\n'
        f'Device {name};\n{pins}\n' + '\n'.join(equations) + '\n')
    r.run('cupl', ['-jax', 'b'])
    model = Model(dev, read_jed(dev, r.work / 'b.jed'))
    outputs = [p for pair in regs for p in pair]
    order = ins + controls + outputs

    def logical(pin, level):
        if pin in inverted and level in (0, 1):
            return 1 - level
        if pin in inverted and level in ('H', 'L'):
            return 'LH'[level == 'L']
        return level

    def step(inputs, clocks=(), oe=None, pl=None, ps=None, drive=None):
        oe, pl, ps, drive = oe or {}, pl or {}, ps or {}, drive or {}
        out = model.step(inputs, clocks=clocks, oe=oe, pl=pl, ps=ps, drive=drive)
        levels = {p: inputs.get(p, 0) for p in ins}
        for _, clock, enable, preload, reset in dev.banks:
            levels[clock] = 'C' if clock in clocks else 0
            levels[enable] = oe.get(enable, 0)
            levels[preload] = pl.get(preload, 1)
            if reset:
                levels[reset] = ps.get(reset, 1)
        levels.update({p: out[p] for p in outputs})
        levels.update(drive)
        lines.append(''.join('X' if levels[p] is X else str(logical(p, levels[p])) for p in order))
        return out

    lines = []
    zero = {p: 0 for p in ins}
    first = step(zero)
    # A5: registers start low, every output high.
    assert all(first[p] == 'H' for p in outputs), first
    for _ in range(40):
        inputs = {p: rnd.randint(0, 1) for p in ins}
        clocks = tuple(b[1] for b in dev.banks if rnd.random() < 0.5)
        oe = {b[2]: int(rnd.random() < 0.3) for b in dev.banks}
        pl = {b[3]: int(rnd.random() > 0.3) for b in dev.banks}
        ps = {b[4]: int(rnd.random() > 0.15) for b in dev.banks if b[4]}
        drive = {}
        for b, bank in enumerate(dev.banks):
            if oe[bank[2]] and not pl[bank[3]]:
                drive.update({p: rnd.randint(0, 1) for p in regs[b]})
        step(inputs, clocks, oe, pl, ps, drive)
    # Deterministic cases: a preload of an enabled bank changes nothing, an
    # undriven (Z) pad loads X, /PS wins over /PL and the clock, an unknown
    # /PS leaves only low registers defined.
    b0 = dev.banks[0]
    step(zero, oe={b0[2]: 1}, pl={b0[3]: 0}, drive={regs[0][0]: 1, regs[0][1]: 0})
    held = step(zero)
    assert held[regs[0][0]] == 'H' and held[regs[0][1]] == 'L', held
    checked = len(lines) - 1
    step(zero, pl={b0[3]: 0})
    assert step(zero) == held
    step(zero, oe={b0[2]: 1}, pl={b0[3]: 0}, drive={regs[0][1]: 1})
    out = step(zero)
    assert out[regs[0][0]] == 'X' and out[regs[0][1]] == 'H', out
    if b0[4]:
        step(zero, oe={b0[2]: 1}, pl={b0[3]: 0}, drive={regs[0][0]: 1, regs[0][1]: 0})
        step({p: 1 for p in ins}, clocks=(b0[1],), oe={b0[2]: 1}, pl={b0[3]: 0}, ps={b0[4]: 0},
             drive={regs[0][0]: 0, regs[0][1]: 0})
        out = step(zero)
        assert all(out[p] == 'H' for p in regs[0]), out
        step(zero, oe={b0[2]: 1}, pl={b0[3]: 0}, drive={regs[0][0]: 1, regs[0][1]: 0})
        step(zero, ps={b0[4]: X})
        out = step(zero)
        assert out[regs[0][0]] == 'H' and out[regs[0][1]] == 'X', out
    header = ('Name b; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\n'
              f'Device {name};\nORDER: ' + ', '.join(names[p] for p in order) + ';\nVECTORS:\n')
    (r.work / 'b.si').write_text(header + '\n'.join(lines) + '\n')
    r.run('csim', [name, 'b'])
    r.run('csim', ['-f', name, 'b'])
    # Each simulation reports a wrong expectation for a preloaded output.
    for pin in regs[0]:
        j = order.index(pin)
        wrong = lines.copy()
        wrong[checked] = lines[checked][:j] + 'LH'[lines[checked][j] == 'L'] + lines[checked][j + 1:]
        (r.work / 'b.si').write_text(header + '\n'.join(wrong) + '\n')
        assert 'user expected' in r.run('csim', [name, 'b'], 1)
        assert 'user expected' in r.run('csim', ['-f', name, 'b'], 1)


def check_sequential(r):
    dev = Device('p32r16')
    a, b = dev.inputs[0], dev.inputs[1]
    lo, hi = dev.pairs[0]
    left = dev.erased()
    dev.row(left, 0, (dev.column(a), 0), (dev.column(lo), 1), route=(0,))
    dev.row(left, 1, (dev.column(b), 0), route=(0, 1))
    (r.work / 'left.jed').write_text(dev.jed(left))
    states = r.run('jedcompare', ['--list-state', 'left.jed'])
    assert all(f'R{p}=0' in states for p in dev.outputs), states
    # A true term steered away from both sums (A4) changes nothing.
    right = left.copy()
    dev.row(right, 5, (dev.column(a), 0), route=())
    (r.work / 'right.jed').write_text(dev.jed(right))
    assert 'Equivalent' in r.run('jedcompare', ['--sequential', 'left.jed', 'right.jed'])
    seed = ['--preload-left', f'R{lo}=s,R{hi}=!s', '--preload-right', f'R{lo}=s,R{hi}=!s']
    assert 'Equivalent' in r.run('jedcompare', ['--sequential', *seed, 'left.jed', 'right.jed'])
    # A term on one sum differs from a term on both.
    right = left.copy()
    right[dev.steering + 2 * 1 + 1] = 1
    (r.work / 'right.jed').write_text(dev.jed(right))
    assert 'Not equivalent' in r.run('jedcompare', ['--sequential', 'left.jed', 'right.jed'], 1)
    # Different preloads are told apart.
    other = ['--preload-left', f'R{lo}=1', '--preload-right', f'R{lo}=0']
    assert 'Not equivalent' in r.run('jedcompare', ['--sequential', *other, 'left.jed', 'left.jed'], 1)
    # Combinational comparison of bypassed maps.
    for d in (Device('p64r32'), Device('p32r16lcc')):
        x, z = d.column(d.inputs[0]), d.column(d.inputs[1])
        left = d.erased()
        for i in range(len(d.banks)):
            d.bypass(left, i)
        d.row(left, 0, (x, 0), (z, 1), route=(1,))
        right = left.copy()
        d.row(right, 7, (x, 0), (z, 1), route=(1,))
        (r.work / 'left.jed').write_text(d.jed(left))
        (r.work / 'right.jed').write_text(d.jed(right))
        assert 'Equivalent' in r.run('jedcompare', ['left.jed', 'right.jed'])
        d.row(right, 7, (x, 0), route=(1,))
        (r.work / 'right.jed').write_text(d.jed(right))
        assert 'Not equivalent' in r.run('jedcompare', ['left.jed', 'right.jed'], 1)
    # The fuse count and package must match.
    (r.work / 'm.jed').write_text(dev.jed(dev.erased()[:-1]))
    r.run('jedcompare', ['m.jed', 'm.jed'], 2)
    (r.work / 'm.jed').write_text(Device('p32r16lcc').jed(dev.erased(), pins=40))
    r.run('jedcompare', ['m.jed', 'm.jed'], 2)


def check_signature(r):
    """The decoder table is used only for the library records it was
    generated from: a moved polarity fuse is refused."""
    dev = Device('p32r16')
    library = r.bindir.parent / 'share/fusecraft/fusecraft.dl'
    entries = images(library.read_bytes())
    bits = dev.erased()
    (r.work / 'm.jed').write_text(dev.jed(bits))
    (r.work / 'm.si').write_text('ORDER: P11, P4;\nVECTORS:\n0H\n')
    for mutate in (False, True):
        parts = catalog.records(entries[dev.name])
        if mutate:
            parts = copy.deepcopy(parts)
            node = next(n for n in parts[7] if n[4] != 14 and n[27])
            struct.pack_into('<I', node, 10, struct.unpack_from('<I', node, 10)[0] + 1)
        (r.work / 'one.dl').write_bytes(catalog.pack_library([dict(name=dev.name, image=binary.image(parts))]))
        text = r.run('csim', ['-f', '-u', 'one.dl', dev.name, 'm'], int(mutate))
        assert not mutate or 'does not match generated routed-plane model' in text, text


def main():
    bindir = Path(sys.argv[1]).resolve()
    rnd = random.Random(1986)
    with tempfile.TemporaryDirectory(prefix='megapal-') as temp:
        r = Runner(bindir, Path(temp))
        for name in DEVICES:
            dev = Device(name)
            check_assumptions(r, dev)
            check_rows(r, dev, rnd)
            check_feedback(r, dev, rnd)
        check_pga(r)
        check_signature(r)
        for args in (('p32r16', 36, 11, 12, 13, 24, 4, 25, 5),
                     ('p32r16lcc', 40, 12, 13, 14, 26, 4, 27, 5),
                     ('p64r32', 73, 1, 2, 3, 29, 71, 30, 72),
                     ('p64r32pga', 76, 1, 2, 3, 30, 74, 31, 75)):
            check_compiled(r, *args)
        for name in DEVICES:
            check_compiled_banks(r, name)
        check_sequential(r)
    print(f'PASS: {r.maps} raw MegaPAL maps, {r.checks} checks')


if __name__ == '__main__':
    main()
