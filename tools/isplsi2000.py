# SPDX-License-Identifier: BSD-2-Clause
"""Compile the ispLSI 2000 fuse layouts into C tables.

devices/readback/isplsi2000/<die>.map describes one die:

    die NAME rows R cols C glbs G ios N mbios M extra E
    glb NAME ROW COL up|down        GLB origins, A0 first
    rails T0 C0 T1 C1 ...           AND rows of the true and complement rail
                                    of GLB inputs 0 to 17; product t is column t
    enable ROW                      the row of the product enable fuses
    gfield NAME R C [R C ...]       a GLB field, first bit first
    io CELL ROW COL up|down SLOT    I/O cell origins and their field layout
    ifield SLOT NAME R C ...        an I/O cell field
    dedicated NAME ROW COL          the pull-up fuse of a dedicated input
    y1reset ROW COL                 intact while Y1 is the reset pin (dies whose
                                    packages share Y1 and RESET)
    pool BLOCK ROW INPUT WIRE HALF  a routing pool switch: in row ROW of pool
                                    block BLOCK, the column of GLB input INPUT
                                    connects wire WIRE to the upper (HALF 0) or
                                    lower GLB of the column
    source BLOCK glb|io GROUP       what the wires of a pool block carry
    local INPUT CODE own OUTPUT     inputs 16 and 17 of a GLB: its own output,
    local INPUT CODE input I MBS    or a dedicated input in megablocks MBS
    gclock CODE pt12|y0|y1|y2 INV   GLB clock codes
    oe CODE never|always|goeN INV|lineM INV
    polarity CODE true|invert       I/O cell output polarity codes
    input CODE                      I/O cell input codes (combinational)
    select BH CODE GLB              output routing: the GLB of the megablock
                                    for cells of band and half BH
    output CLASS OUTPUT             the GLB output of each cell class
    class CLASS ...                 the class of each I/O cell
    const FIELD BIT VALUE           a bit that every fit leaves at VALUE

Offsets of a GLB or I/O cell count rows from its origin: toward row 0 on up
blocks, toward the last row on down blocks. Codes are written first bit
first; '-' is the empty code. packages.txt lists the parts.
"""
import re
import sys
from pathlib import Path

DIES = ['2032', '2032e', '2064', '2064e', '2064v44', '2096', '2096e', '2128', '2128e',
        '2128v100', '2128v84', '2192v']
STEER = [0, 4, 8, 12, 13, 19]
GROUPS = [0, 1, 4, 5]
GFIELDS = ([f'steer.{t}' for t in STEER] + [f'sum.{j}.{k}' for j in range(4) for k in GROUPS] +
           ['oept'] + [f'{f}.{o}' for f in ('xor', 'data', 'mode', 'cntl') for o in range(4)] +
           ['clock', 'clear', 'local.16', 'local.17'])
IFIELDS = ['enable', 'route', 'polarity', 'input', 'slew', 'pull', 'drain']
ROWS = 'A B C D E F G H J K L M N P R T U V W Y'.split()
DEDICATED = ['Y0', 'Y1', 'Y2', 'GOE0', 'GOE1', 'RESET'] + [f'I{k}' for k in range(12)]


class Die:
    pass


def code(text, width, where):
    text = '' if text == '-' else text
    if len(text) != width or set(text) - {'0', '1'}:
        raise ValueError(f'{where}: code {text} is not {width} bits')
    return int(text, 2) if text else 0


def field_c(bits):
    if len(bits) > 8:
        raise ValueError('field too wide')
    pairs = ', '.join(f'{{{r}, {c}}}' for r, c in bits)
    return f'{{{len(bits)}, {{{pairs}}}}}' if bits else '{0, {{0, 0}}}'


def read_die(path):
    d = Die()
    d.glbs, d.ios, d.gfields, d.slots, d.dedicated = [], [], {}, {}, []
    d.pool, d.sources, d.locals, d.clocks, d.oes = {}, {}, [], [], []
    d.polarity, d.inputs, d.selects, d.outputs, d.classes, d.consts = [], [], [], {}, [], []
    d.y1reset = None
    for n, line in enumerate(path.read_text().splitlines()):
        w = line.partition('#')[0].split()
        if not w:
            continue
        where = f'{path.name}:{n + 1}'
        k = w[0]
        if k == 'die':
            d.name = w[1]
            v = dict(zip(w[2::2], map(int, w[3::2])))
            d.rows, d.cols, d.nglb, d.nio = v['rows'], v['cols'], v['glbs'], v['ios']
            d.mbios, d.extra = v['mbios'], v['extra']
        elif k == 'glb':
            if w[1] != f'{"ABCDEFGH"[len(d.glbs) // 8]}{len(d.glbs) % 8}':
                raise ValueError(f'{where}: GLBs out of order')
            d.glbs.append((int(w[2]), int(w[3]), w[4] == 'up'))
        elif k == 'rails':
            d.rails = list(map(int, w[1:]))
        elif k == 'enable':
            d.enable = int(w[1])
        elif k == 'gfield':
            v = list(map(int, w[2:]))
            d.gfields[w[1]] = list(zip(v[::2], v[1::2]))
        elif k == 'io':
            if int(w[1]) != len(d.ios):
                raise ValueError(f'{where}: I/O cells out of order')
            d.ios.append([int(w[2]), int(w[3]), w[4] == 'up', int(w[5])])
        elif k == 'ifield':
            v = list(map(int, w[3:]))
            d.slots.setdefault(int(w[1]), {})[w[2]] = list(zip(v[::2], v[1::2]))
        elif k == 'dedicated':
            d.dedicated.append((w[1], int(w[2]), int(w[3])))
        elif k == 'pool':
            b, row, inp, wire, half = map(int, w[1:])
            if (b, row, inp) in d.pool:
                raise ValueError(f'{where}: repeated switch')
            d.pool[(b, row, inp)] = (wire, half)
        elif k == 'source':
            d.sources[int(w[1])] = (w[2] == 'io', int(w[3]))
        elif k == 'local':
            d.locals.append((int(w[1]), w[2], w[3], w[4], w[5] if len(w) > 5 else ''))
        elif k == 'gclock':
            d.clocks.append((w[1], w[2], int(w[3])))
        elif k == 'oe':
            d.oes.append((w[1], w[2], int(w[3]) if len(w) > 3 else 0))
        elif k == 'polarity':
            d.polarity.append((w[1], w[2] == 'invert'))
        elif k == 'input':
            d.inputs.append(w[1])
        elif k == 'select':
            d.selects.append((w[1], w[2], int(w[3])))
        elif k == 'output':
            d.outputs[w[1]] = int(w[2])
        elif k == 'class':
            d.classes += w[1:]
        elif k == 'y1reset':
            d.y1reset = (int(w[1]), int(w[2]))
        elif k == 'const':
            d.consts.append((w[1], int(w[2]), int(w[3])))
        else:
            raise ValueError(f'{where}: unknown line')
    return d


def check(d):
    if len(d.glbs) != d.nglb or len(d.ios) != d.nio or len(d.classes) != d.nio:
        raise ValueError(f'{d.name}: counts')
    if len(d.rails) != 36 or set(d.gfields) - set(GFIELDS):
        raise ValueError(f'{d.name}: GLB fields')
    up = {g[0] for g in d.glbs if g[2]}
    down = {g[0] for g in d.glbs if not g[2]}
    if len(up) != 1 or len(down) != 1:
        raise ValueError(f'{d.name}: GLB rows')
    d.poolrow, last = up.pop() + 1, down.pop() - 1
    d.blocks = max(b for b, _, _ in d.pool) + 1
    d.subs = max(r for _, r, _ in d.pool) + 1
    if d.blocks * d.subs != last - d.poolrow + 1 or sorted(d.sources) != list(range(d.blocks)):
        raise ValueError(f'{d.name}: routing pool rows')
    # Every named fuse lies on its own position, outside the pool rows.
    used = {}

    def place(r, c, what):
        if not (0 <= r < d.rows and 0 <= c < d.cols) or d.poolrow <= r <= last or (r, c) in used:
            raise ValueError(f'{d.name}: {what} at {r},{c}')
        used[(r, c)] = what

    for g, (row, col, isup) in enumerate(d.glbs):
        rr = (lambda x: row - x) if isup else (lambda x: row + x)
        for t in range(20):
            for x in d.rails + [d.enable]:
                place(rr(x), col + t, f'GLB {g} array')
        for name, bits in d.gfields.items():
            for r, c in bits:
                place(rr(r), col + c, f'GLB {g} {name}')
    for i, (row, col, isup, slot) in enumerate(d.ios):
        for name, bits in d.slots[slot].items():
            for r, c in bits:
                place(row - r if isup else row + r, col + c, f'I/O {i} {name}')
    for name, r, c in d.dedicated:
        place(r, c, name)
    if d.y1reset:
        place(*d.y1reset, 'Y1 reset')


def emit(d):
    s = d.name
    # Merge I/O cell layouts that are alike.
    layouts, slot_of = [], {}
    for slot in sorted(d.slots):
        f = d.slots[slot]
        key = tuple(tuple(f.get(n, ())) for n in IFIELDS)
        if key not in layouts:
            layouts.append(key)
        slot_of[slot] = layouts.index(key)
    yield f'static const lsi2_glb_t glbs_{s}[] = {{'
    yield ', '.join(f'{{{r}, {c}, {int(u)}}}' for r, c, u in d.glbs) + '};'
    groups = sorted({c[:2] for c in d.classes})
    yield f'static const lsi2_io_t ios_{s}[] = {{'
    yield ',\n'.join(f'{{{r}, {c}, {int(u)}, {slot_of[sl]}, {groups.index(d.classes[i][:2])}, '
                     f'{d.outputs[d.classes[i]]}}}' for i, (r, c, u, sl) in enumerate(d.ios)) + '};'
    yield f'static const unsigned char rails_{s}[] = {{{", ".join(map(str, d.rails))}}};'
    yield f'static const lsi2_field_t gfields_{s}[GF_COUNT] = {{'
    yield ',\n'.join(field_c(d.gfields.get(n, [])) for n in GFIELDS) + '};'
    yield f'static const lsi2_field_t ifields_{s}[][IF_COUNT] = {{'
    yield ',\n'.join('{' + ', '.join(field_c(list(f)) for f in key) + '}' for key in layouts) + '};'
    widths = {n: len(d.gfields.get(n, [])) for n in GFIELDS}
    iwidths = {n: len(layouts[0][k]) for k, n in enumerate(IFIELDS)}
    for key in layouts:
        if any(len(key[k]) != iwidths[n] for k, n in enumerate(IFIELDS)):
            raise ValueError(f'{s}: I/O field widths differ')
    pool = []
    for b in range(d.blocks):
        for r in range(d.subs):
            for i in range(16):
                v = d.pool.get((b, r, i))
                pool.append(0 if v is None else 1 + 2 * v[0] + v[1])
    yield f'static const unsigned char pool_{s}[] = {{{", ".join(map(str, pool))}}};'
    yield (f'static const unsigned char sources_{s}[] = {{' +
           ', '.join(str(128 * io + g) for io, g in (d.sources[b] for b in range(d.blocks))) + '};')
    rows = []
    for inp, c, kind, src, mbs in d.locals:
        w = widths[f'local.{inp}']
        if kind == 'own':
            rows.append(f'{{{inp - 16}, {code(c, w, s)}, 0, {int(src)}, 0}}')
        else:
            mask = sum(1 << 'ABCDEFGH'.index(m) for m in mbs)
            rows.append(f'{{{inp - 16}, {code(c, w, s)}, 1, {int(src[1:])}, {mask}}}')
    yield f'static const lsi2_local_t locals_{s}[] = {{{", ".join(rows)}}};'
    src = {'pt12': 0, 'y0': 1, 'y1': 2, 'y2': 3}
    yield (f'static const lsi2_code_t clocks_{s}[] = {{' + ', '.join(
        f'{{{code(c, widths["clock"], s)}, {src[k]}, 0, {v}}}' for c, k, v in d.clocks) + '};')
    rows = []
    for c, kind, inv in d.oes:
        v = code(c, iwidths['enable'], s)
        if kind == 'never':
            rows.append(f'{{{v}, 0, 0, 0}}')
        elif kind == 'always':
            rows.append(f'{{{v}, 1, 0, 0}}')
        elif kind.startswith('goe'):
            rows.append(f'{{{v}, 2, {int(kind[3:])}, {inv}}}')
        elif kind.startswith('line'):
            rows.append(f'{{{v}, 3, {"ABCDEFGH".index(kind[4:])}, {inv}}}')
        else:
            raise ValueError(f'{s}: enable {kind}')
    yield f'static const lsi2_code_t oes_{s}[] = {{{", ".join(rows)}}};'
    yield (f'static const lsi2_code_t polarity_{s}[] = {{' + ', '.join(
        f'{{{code(c, iwidths["polarity"], s)}, {int(v)}, 0, 0}}' for c, v in d.polarity) + '};')
    yield (f'static const lsi2_code_t inputs_{s}[] = {{' + ', '.join(
        f'{{{code(c, iwidths["input"], s)}, 0, 0, 0}}' for c in d.inputs) + '};')
    yield (f'static const lsi2_code_t selects_{s}[] = {{' + ', '.join(
        f'{{{code(c, iwidths["route"], s)}, {groups.index(g)}, {v}, 0}}' for g, c, v in d.selects) + '};')
    rows = []
    for name, bit, value in d.consts:
        if name in GFIELDS:
            rows.append(f'{{{code(str(value), 1, s)}, 1, {GFIELDS.index(name)}, {bit}}}')
        else:
            rows.append(f'{{{code(str(value), 1, s)}, 0, {IFIELDS.index(name)}, {bit}}}')
    yield f'static const lsi2_code_t consts_{s}[] = {{{", ".join(rows) or "{0, 0, 0, 0}"}}};'
    ded = {name: (r, c) for name, r, c in d.dedicated}
    yield (f'static const lsi2_pos_t dedicated_{s}[] = {{' + ', '.join(
        f'{{{ded[n][0]}, {ded[n][1]}}}' if n in ded else '{0, 0}' for n in DEDICATED) + '};')
    n = lambda t: f'sizeof({t}_{s}) / sizeof({t}_{s}[0])'
    yield (f'#define DIE_{s.upper()} {{"{s}", {d.rows}, {d.cols}, {d.nglb}, {d.nio}, {d.mbios}, '
           f'{d.extra}, {d.enable}, {d.poolrow}, {d.blocks}, {d.subs}, glbs_{s}, ios_{s}, rails_{s}, '
           f'gfields_{s}, ifields_{s}, pool_{s}, sources_{s}, dedicated_{s}, '
           f'locals_{s}, {n("locals")}, clocks_{s}, {n("clocks")}, oes_{s}, {n("oes")}, '
           f'polarity_{s}, {n("polarity")}, inputs_{s}, {n("inputs")}, selects_{s}, {n("selects")}, '
           f'consts_{s}, {len(d.consts)}, {int(bool(d.y1reset))}, '
           f'{d.y1reset[0] if d.y1reset else 0}, {d.y1reset[1] if d.y1reset else 0}}}')


def ball(text, grid, where):
    m = re.fullmatch(r'([A-Z]{1,2})([0-9]{1,2})', text)
    if not m or m.group(1) not in ROWS or not 1 <= int(m.group(2)) <= grid:
        raise ValueError(f'{where}: invalid ball {text}')
    return ROWS.index(m.group(1)) * grid + int(m.group(2))


def packages(path, dies):
    rows = []
    for n, line in enumerate(path.read_text().splitlines()):
        w = line.partition('#')[0].split()
        if not w:
            continue
        where = f'{path.name}:{n + 1}'
        name, die, prefix, package, speeds = w[:5]
        pins, grid, drain = int(w[5]), int(w[6]), int(w[7])
        d = dies[die]
        if not re.fullmatch(r'isplsi2\d{3}(a|e|ve|vl)l[jtqb]\d+', name) or \
                name != f'isplsi{prefix}{package}'.lower() or (grid and pins % grid):
            raise ValueError(f'{where}: bad part')
        io, ded = [0] * d.nio, [0] * len(DEDICATED)
        for cell in w[8:]:
            k, _, v = cell.partition('=')
            pin = ball(v, grid, where) if grid else int(v)
            if not 1 <= pin <= pins:
                raise ValueError(f'{where}: pin {v} out of range')
            if k.startswith('IO'):
                io[int(k[2:])] = pin
            else:
                ded[DEDICATED.index(k)] = pin
        # Some packages bond two dedicated inputs (Y0 and GOE1) to one pin.
        used = [p for p in io if p]
        if len(used) != len(set(used)) or set(used) & set(ded):
            raise ValueError(f'{where}: pin used twice')
        yield f'static const unsigned short bond{len(rows)}[] = {{{", ".join(map(str, io))}}};'
        rows.append(f'{{"{name}", "{prefix}", "{package}", "{speeds}", {DIES.index(die)}, {pins}, '
                    f'{grid}, {drain}, {{{", ".join(map(str, ded))}}}, bond{len(rows)}}}')
    yield 'static const lsi2_package_t lsi2_packages[] = {'
    yield ',\n'.join(rows)
    yield '};'


def generate(folder):
    yield '/* Generated by tools/isplsi2000.py */'
    dies = {}
    for name in DIES:
        d = read_die(folder / f'{name}.map')
        check(d)
        dies[name] = d
        yield from emit(d)
    yield 'static const lsi2_die_t lsi2_dies[] = {'
    yield ',\n'.join(f'DIE_{name.upper()}' for name in DIES)
    yield '};'
    yield from packages(folder / 'packages.txt', dies)


if __name__ == '__main__':
    Path(sys.argv[2]).write_text('\n'.join(generate(Path(sys.argv[1]))) + '\n')
