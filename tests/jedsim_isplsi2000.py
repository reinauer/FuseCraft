# SPDX-License-Identifier: BSD-2-Clause
"""Build ispLSI 2000 maps from the layouts of devices/readback/isplsi2000."""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

FOLDER = Path(__file__).resolve().parents[1] / 'devices' / 'readback' / 'isplsi2000'
ROWS = 'A B C D E F G H J K L M N P R T U V W Y'.split()


class Layout:
    """One die: the fuse positions of devices/readback/isplsi2000/DIE.map."""

    def __init__(self, die):
        self.glbs, self.ios, self.gfields, self.slots, self.pool = [], [], {}, {}, {}
        self.sources, self.locals, self.clocks, self.oes = {}, [], {}, {}
        self.y1reset = None
        self.polarity, self.inputs, self.selects, self.outputs, self.classes = {}, [], {}, {}, []
        for line in (FOLDER / f'{die}.map').read_text().splitlines():
            w = line.partition('#')[0].split()
            if not w:
                continue
            k = w[0]
            if k == 'die':
                v = dict(zip(w[2::2], map(int, w[3::2])))
                self.rows, self.cols, self.mbios = v['rows'], v['cols'], v['mbios']
                self.count, self.extra = v['rows'] * v['cols'] + v['extra'], v['extra']
            elif k == 'glb':
                self.glbs.append((int(w[2]), int(w[3]), w[4] == 'up'))
            elif k == 'rails':
                self.rails = list(map(int, w[1:]))
            elif k == 'enable':
                self.enable = int(w[1])
            elif k == 'gfield':
                v = list(map(int, w[2:]))
                self.gfields[w[1]] = list(zip(v[::2], v[1::2]))
            elif k == 'io':
                self.ios.append((int(w[2]), int(w[3]), w[4] == 'up', int(w[5])))
            elif k == 'ifield':
                v = list(map(int, w[3:]))
                self.slots.setdefault(int(w[1]), {})[w[2]] = list(zip(v[::2], v[1::2]))
            elif k == 'pool':
                self.pool[tuple(map(int, w[1:4]))] = (int(w[4]), int(w[5]))
            elif k == 'source':
                self.sources[int(w[1])] = (w[2], int(w[3]))
            elif k == 'local':
                self.locals.append(w[1:])
            elif k == 'gclock':
                self.clocks[(w[2], int(w[3]))] = w[1]
            elif k == 'oe':
                self.oes[(w[2], int(w[3]) if len(w) > 3 else 0)] = w[1]
            elif k == 'polarity':
                self.polarity[w[2]] = w[1]
            elif k == 'input':
                self.inputs.append(w[1])
            elif k == 'select':
                self.selects[(w[1], int(w[3]))] = w[2]
            elif k == 'output':
                self.outputs[w[1]] = int(w[2])
            elif k == 'class':
                self.classes += w[1:]
            elif k == 'y1reset':
                self.y1reset = (int(w[1]), int(w[2]))
        up = [r for r, _, u in self.glbs if u][0]
        self.poolrow = up + 1
        self.subs = max(s for _, s, _ in self.pool) + 1


class Map:
    def __init__(self, layout):
        self.l = layout
        # The fuses after the array of some dies are always 0.
        self.bits = bytearray(b'1' * (layout.count - layout.extra) + b'0' * layout.extra)

    def set(self, row, col, value):
        w = self.l.cols
        x = (2 * w - 1 - col) // 2 if col & 1 else (w - 2 - col) // 2
        self.bits[row * w + x] = 48 + value

    def at(self, origin, r, c, value):
        row, col, up = origin[:3]
        self.set(row - r if up else row + r, col + c, value)

    def gfield(self, g, name, code):
        for (r, c), v in zip(self.l.gfields[name], '' if code == '-' else code):
            self.at(self.l.glbs[g], r, c, int(v))

    def ifield(self, io, name, code):
        f = self.l.slots[self.l.ios[io][3]].get(name, [])
        for (r, c), v in zip(f, '' if code == '-' else code):
            self.at(self.l.ios[io], r, c, int(v))

    def route(self, g, io, used=()):
        """Join the pad of an I/O cell to a free input of GLB g."""
        row, col, up = self.l.glbs[g]
        for (block, sub, k), (wire, half) in sorted(self.l.pool.items()):
            kind, group = self.l.sources[block]
            if kind == 'io' and group * 16 + 15 - wire == io and half == (0 if up else 1) \
                    and k not in used:
                self.set(self.l.poolrow + block * self.l.subs + sub, col + 2 + k, 0)
                self.ifield(io, 'input', self.l.inputs[0])
                return k
        raise ValueError(f'no route from I/O {io} to GLB {g}')

    def product(self, g, t, literals):
        self.at(self.l.glbs[g], self.l.enable, t, 0)
        for k, negated in literals:
            self.at(self.l.glbs[g], self.l.rails[2 * k + negated], t, 0)

    def drive(self, io, g, oe=('always', 0), polarity='true'):
        cls = self.l.classes[io]
        self.ifield(io, 'enable', self.l.oes[oe])
        self.ifield(io, 'route', self.l.selects[(cls[:2], g % 8)])
        self.ifield(io, 'polarity', self.l.polarity[polarity])


def packages():
    for line in (FOLDER / 'packages.txt').read_text().splitlines():
        if line.startswith('#'):
            continue
        w = line.split()
        cells = dict(c.split('=') for c in w[8:])
        grid = int(w[6])

        def pin(v):
            if not grid:
                return int(v)
            m = re.fullmatch(r'([A-Z]+)(\d+)', v)
            return ROWS.index(m[1]) * grid + int(m[2])
        yield dict(name=w[0], die=w[1], part=f'ispLSI{w[2]}-{w[4].split(",")[0]}{w[3]}',
                   drain=w[7] == '1', pins={k: pin(v) for k, v in cells.items()},
                   ball={pin(v): v for v in cells.values()} if grid else {})


def output_cell(layout, pkg, g, o, avoid=()):
    for io, cls in enumerate(layout.classes):
        if io // layout.mbios == g // 8 and layout.outputs[cls] == o and \
                (cls[:2], g % 8) in layout.selects and f'IO{io}' in pkg['pins'] and io not in avoid:
            return io
    raise ValueError('no output cell')


def input_cell(layout, pkg, g, avoid=()):
    for io in range(len(layout.ios)):
        if f'IO{io}' in pkg['pins'] and io not in avoid:
            try:
                Map(layout).route(g, io)
                return io
            except ValueError:
                continue
    raise ValueError('no input cell')


def register(pkg):
    """A D register of GLB A0 on Y0, data from a pad, cleared by RESET."""
    lay = Layout(pkg['die'])
    m = Map(lay)
    y = output_cell(lay, pkg, 0, 0)
    d = input_cell(lay, pkg, 0, (y,))
    k = m.route(0, d)
    m.product(0, 13, [(k, 0)])
    m.gfield(0, 'mode.0', '11')
    m.gfield(0, 'data.0', '0')
    m.gfield(0, 'clock', lay.clocks[('y0', 0)])
    m.gfield(0, 'clear', '11')
    m.drive(y, 0)
    pins = pkg['pins']
    return m, dict(d=pins[f'IO{d}'], c=pins['Y0'], r=pins['RESET'], y=pins[f'IO{y}']), (d, y)


def image(part, bits):
    return (f'\x02PART NAME : {part}\n*QF{len(bits)}*G0*L0 '.encode() + bytes(bits) + b'*\x030000')


def first_packages():
    seen = set()
    for pkg in packages():
        if pkg['die'] not in seen:
            seen.add(pkg['die'])
            yield pkg


def images():
    for pkg in first_packages():
        m, pins, _ = register(pkg)
        Path('lsi.jed').write_bytes(image(pkg['part'], m.bits))
        yield pkg['name'], dict(pins=pins, inputs=list('dcr'), outputs=['y'], bidir=[],
                                steps=['000', '101', '111', '001', '000', '101', '111'],
                                expect=list('LLHHLLH'))


def check(tool):
    def run(data, *args, fmt='graph-json', error=None):
        Path('lsi.jed').write_bytes(data)
        p = subprocess.run([tool, '--equations', f'--format={fmt}', *args, 'lsi.jed'],
                           capture_output=True, text=True, timeout=30)
        if error:
            assert p.returncode == 2 and error in p.stderr and not p.stdout, (args, p.stderr)
            return None
        assert p.returncode == 0, (args, p.stderr)
        return json.loads(p.stdout) if fmt == 'graph-json' else p.stdout

    listed = subprocess.check_output([tool, '--devices'], text=True)
    found = set()
    for pkg in packages():
        m, pins, _ = register(pkg)
        data = image(pkg['part'], m.bits)
        model = run(data, '--strict')
        name = pkg['name']
        found.add(name)
        assert model['device'] == name and len(model['storage']) == 1, (name, model['device'])
        ports = {p['pin']: p for p in model['ports']}
        assert set(ports) == set(pins.values()), (name, sorted(ports), pins)
        assert ports[pins['y']]['output'] and not ports[pins['d']]['output']
        for pin, ball in pkg['ball'].items():
            if pin in ports:
                assert ports[pin]['ball'] == ball, (name, pin, ports[pin])
        assert model == run(data, '-d', name)
        run(data.replace(b'G0', b'G1'), error='security')
        run(data.replace(b'G0', b'QP1*G0'), error='package mismatch')
        other = 'isplsi2032alt44' if name != 'isplsi2032alt44' else 'isplsi2032alj44'
        run(data, '-d', other, error='disagree')
    assert found == {r.split()[0] for r in listed.splitlines() if r.startswith('isplsi2')}

    pkg = next(packages())
    lay = Layout(pkg['die'])
    m, pins, (d, y) = register(pkg)
    text = run(image(pkg['part'], m.bits), fmt='text')
    assert f'GLBA0Q0.ar  =>\n    !P{pins["r"]}\n' in text, text
    assert run(image(pkg['part'], m.bits[:-1]), error='fuse count') is None
    run(image('ispLSI2032A-110LX44', m.bits), error='unknown ispLSI 2000')
    # A fuse the layout does not name.
    m2, _, _ = register(pkg)
    m2.set(lay.poolrow, 0, 0)
    run(image(pkg['part'], m2.bits), error='unknown ispLSI 2000 fuse')
    # Two wires on one GLB input.
    m2, _, _ = register(pkg)
    e = input_cell(lay, pkg, 0, (d, y))
    k = Map(lay).route(0, d)
    first = [key for key, (wire, half) in sorted(lay.pool.items())
             if key[2] == k and half == 0 and lay.sources[key[0]] == ('io', d // 16)
             and d // 16 * 16 + 15 - wire == d][0]
    block, sub, _ = [key for key, (wire, half) in sorted(lay.pool.items())
                     if key[2] == k and half == 0 and key != first][0]
    m2.set(lay.poolrow + block * lay.subs + sub, 2 + k, 0)
    run(image(pkg['part'], m2.bits), error='multiple ispLSI 2000 routes')
    # Y1 of the 2032 clocks a register only when its reset fuse is
    # programmed; the device then has no reset pin.
    m2, _, _ = register(pkg)
    m2.gfield(0, 'clock', lay.clocks[('y1', 0)])
    run(image(pkg['part'], m2.bits), error='ispLSI 2000 Y1 is the reset pin')
    m2.set(*lay.y1reset, 0)
    text = run(image(pkg['part'], m2.bits), fmt='text')
    assert f'GLBA0Q0.ck  =>\n    P{pkg["pins"]["Y1"]}\n' in text and '.ar' not in text, text
    options = subprocess.check_output([tool, '--options', 'lsi.jed'], text=True)
    assert 'y1-reset off' in options and 'y2-input off' in options, options

    # Output 0 XORs the sum of products 14 to 19 with product 13.
    m = Map(lay)
    ke = m.route(0, e)
    kd = m.route(0, d, (ke,))
    m.product(0, 13, [(ke, 0)])
    m.product(0, 14, [(kd, 1)])
    m.gfield(0, 'steer.13', '1')
    m.gfield(0, 'sum.3.5', '1')
    m.gfield(0, 'mode.0', '10')
    m.gfield(0, 'xor.0', '01')
    m.drive(y, 0, polarity='invert')
    pd, pe, py = (pkg['pins'][f'IO{i}'] for i in (d, e, y))
    text = run(image(pkg['part'], m.bits), fmt='text')
    assert f'P{py}  =>\n    !GLBA0Q0\n' in text, text
    assert f'GLBA0Q0  =>\n    ( !P{pd} )\n  $ ( P{pe} )\n' in text, text
    # Without the steering, product 13 joins the sum and the XOR inverts.
    m.gfield(0, 'steer.13', '0')
    text = run(image(pkg['part'], m.bits), fmt='text')
    assert f'!GLBA0Q0  =>\n    P{pe}\n  # !P{pd}\n' in text, text
    # A global enable pin, then product 19 of the megablock's enable GLB.
    m, pins, (d, y) = register(pkg)
    m.drive(y, 0, oe=('goe0', 0))
    text = run(image(pkg['part'], m.bits), fmt='text')
    assert f'P{pins["y"]}.oe  =>\n    P{pkg["pins"]["GOE0"]}\n' in text, text
    ke = m.route(0, e, (k,))
    m.product(0, 19, [(ke, 0)])
    m.gfield(0, 'steer.19', '1')
    m.gfield(0, 'oept', '0')
    m.drive(y, 0, oe=('lineA', 1))
    text = run(image(pkg['part'], m.bits), fmt='text')
    assert f'!P{pins["y"]}.oe  =>\n    P{pe}\n' in text, text
    m.gfield(0, 'oept', '1')
    run(image(pkg['part'], m.bits), error='missing ispLSI 2000 output enable product')

    # Open drain where the package has it, refused elsewhere.
    for pkg in packages():
        if pkg['drain']:
            break
    lay = Layout(pkg['die'])
    m, pins, (d, y) = register(pkg)
    m.ifield(y, 'drain', '0')
    model = run(image(pkg['part'], m.bits))
    port = [p for p in model['ports'] if p['pin'] == pins['y']][0]
    assert port['open_drain'] and port['enable'] != 1, port
    assert 'OE = OE & !output' in run(image(pkg['part'], m.bits), fmt='text')
    pkg = [p for p in packages() if p['die'] == '2032e'][0]
    m, pins, (d, y) = register(pkg)
    m.ifield(y, 'drain', '0')
    run(image(pkg['part'], m.bits), error='unverified ispLSI 2000 open drain')

    # Inputs 16 and 17 take a dedicated input in some megablocks.
    pkg = [p for p in packages() if p['die'] == '2096'][0]
    lay = Layout('2096')
    m = Map(lay)
    y = output_cell(lay, pkg, 8, 0)
    m.product(8, 13, [(16, 0)])
    m.gfield(8, 'mode.0', '01')
    m.gfield(8, 'local.16', '00')
    m.drive(y, 8)
    text = run(image(pkg['part'], m.bits), fmt='text')
    assert f'P{pkg["pins"][f"IO{y}"]}  =>\n    P{pkg["pins"]["I2"]}\n' in text, text
    # Megablock A has no dedicated input there.
    m = Map(lay)
    y = output_cell(lay, pkg, 0, 0)
    m.product(0, 13, [(16, 0)])
    m.gfield(0, 'mode.0', '01')
    m.gfield(0, 'local.16', '00')
    m.drive(y, 0)
    run(image(pkg['part'], m.bits), error='unverified ispLSI 2000 dedicated input selection')

def main():
    tool = os.path.abspath(sys.argv[1])
    prev = os.getcwd()
    with tempfile.TemporaryDirectory() as tmp:
        os.chdir(tmp)
        try:
            check(tool)
        finally:
            # Windows cannot remove the working directory.
            os.chdir(prev)
    print('ispLSI 2000 maps decoded')


if __name__ == '__main__':
    main()
