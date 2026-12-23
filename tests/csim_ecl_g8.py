#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Independent ECL G8 AND, routing, bypass, latch and pad-feedback maps."""
import itertools
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from devlang import binary, catalog

# AMD 1988 p.5-384/385 supplies mode/gate semantics; Data I/O September
# 1990 pp.40/41 supplies coordinates. Its reversed mux labels are unused.
COLUMNS = (2, 1, 3, 4, 9, 5, 10, 7, 11, 8, 13, 17, 14, 18, 15, 20, 16, 21, 22, 23)
OUTPUTS = (4, 5, 7, 8, 17, 18, 20, 21)
MAP = [0, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
       16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]
EVENTS = [(0,0,0), (0,0,1), (1,1,0), (1,0,1), (1,0,0),
          (0,1,1), (0,1,0), (0,0,1), (0,0,0)]


def blank(modes=None):
    return [0]*1280 + ([1]*8 if modes is None else list(modes)) + [1]*64


def route(bits, cell, row, *columns):
    assert row//8 == cell//2
    bits[40*row:40*(row+1)] = [1]*40
    for column in columns:
        bits[40*row+column] = 0
    bits[1288+2*row:1290+2*row] = [1, 1]
    bits[1288+2*row+cell%2] = 0


def vectors(modes, cells, source, observed):
    """Settle the physical gated network without consulting device records."""
    state, rows = [None]*8, []
    order = [1, 13] + ([] if source in (1, 13) else [source])
    for left, right, data in EVENTS:
        values = {1: left, 13: right}
        if source not in values:
            values[source] = data
        for _ in range(16):
            before = state.copy()
            for cell in range(8):
                if modes[cell] or not (left if cell < 4 else right):
                    pin, inverse = cells.get(cell, (None, 0))
                    value = (before[OUTPUTS.index(pin)] if pin in OUTPUTS else
                             values[pin] if pin is not None else 0)
                    state[cell] = None if value is None else value ^ inverse
            if state == before:
                break
        else:
            raise AssertionError('nonconvergent physical feedback reference')
        rows.append(''.join(str(values[p]) for p in order) +
                    ''.join('X' if state[c] is None else 'LH'[state[c]] for c in observed))
    return order, rows


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='csim-ecl-g8-') as temporary:
        work = Path(temporary)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name in ('p1020g8', 'p1020g8lcc'):
            mapping = MAP if name.endswith('lcc') else list(range(25))
            pins = 28 if name.endswith('lcc') else 24

            def write(bits, filename='test.jed', qp=None, mnemonic=name):
                heading = 'Device ' + mnemonic if mnemonic else 'raw'
                (work / filename).write_text(f'\x02{heading}\n*QF{len(bits)}*QP{pins if qp is None else qp}*L0 ' +
                                             ''.join(map(str, bits)) + '*\x030000\n')

            def simulate(bits, cells, source=2, observed=(0,)):
                nonlocal maps
                write(bits)
                order, rows = vectors(bits[1280:1288], cells, source, observed)
                header = 'ORDER:' + ','.join(f'P{mapping[p]}' for p in order) + ',' + \
                         ','.join(f'P{mapping[OUTPUTS[c]]}' for c in observed) + ';\nVECTORS:\n'
                (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
                text = run('csim', ['-fl', '-u', library, name, 'test'])
                assert len(re.findall(r'^\d{4}:', text, re.M)) == len(rows)
                rows[-1] = rows[-1][:-1] + ('H' if rows[-1][-1] == 'L' else 'L')
                (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
                assert 'user expected' in run('csim', ['-fl', '-u', library, name, 'test'], 1)
                maps += 1

            # Every dedicated literal in every product row, either route,
            # and both storage modes. Gate literals are used in bypass mode.
            inputs = [p for p in COLUMNS if p not in OUTPUTS]
            for row, source, inverse, side, mode in itertools.product(
                    range(32), inputs, (0, 1), (0, 1), (0, 1)):
                if source in (1, 13) and mode == 0:
                    continue
                cell = row//8*2 + side
                bits = blank()
                bits[1280+cell] = mode
                route(bits, cell, row, 2*COLUMNS.index(source)+inverse)
                simulate(bits, {cell: (source, inverse)}, source, (cell,))

            # Every feedback column reaches every product row. The source
            # is a direct output; the destination may hold or follow it.
            for row, source_cell, inverse, mode in itertools.product(
                    range(32), range(8), (0, 1), (0, 1)):
                cell = 2*(row//8)
                if cell == source_cell:
                    cell += 1
                source_row = 8*(source_cell//2)
                if source_row == row:
                    source_row += 1
                bits = blank()
                bits[1280+cell] = mode
                route(bits, source_cell, source_row, 0)
                route(bits, cell, row, 2*COLUMNS.index(OUTPUTS[source_cell])+inverse)
                simulate(bits, {source_cell: (2, 0), cell: (OUTPUTS[source_cell], inverse)},
                         observed=(source_cell, cell))

            # Latched source pads feed the same physical columns. Exercise
            # independent banks and each destination's hold/bypass choice.
            for source_cell, cell, inverse, mode in itertools.product(
                    range(8), range(8), (0, 1), (0, 1)):
                if source_cell == cell:
                    continue
                bits = blank()
                bits[1280+source_cell] = 0
                bits[1280+cell] = mode
                route(bits, source_cell, 8*(source_cell//2), 0)
                row = 8*(cell//2) + (source_cell//2 == cell//2)
                route(bits, cell, row, 2*COLUMNS.index(OUTPUTS[source_cell])+inverse)
                simulate(bits, {source_cell: (2, 0), cell: (OUTPUTS[source_cell], inverse)},
                         observed=(source_cell, cell))

            for modes in itertools.product((0, 1), repeat=8):
                bits = blank(modes)
                for cell in range(8):
                    route(bits, cell, 8*(cell//2)+cell%2, 0)
                simulate(bits, {cell: (2, 0) for cell in range(8)}, observed=tuple(range(8)))

            # False rows may retain both routes; a live row cannot drive
            # both destinations. Clear previous vectors before error tests.
            (work / 'test.si').write_text('')
            for row in range(32):
                bits = blank()
                route(bits, 2*(row//8), row, 0)
                bits[1288+2*row:1290+2*row] = [0, 0]
                write(bits)
                assert 'steered to both outputs' in run('csim', ['-fl', '-u', library, name, 'test'], 1)
                run('jedcompare', ['-u', library, 'test.jed', 'test.jed'], 2)
            for value in (0, 1):
                bits = blank([value]*8)
                for cell in range(8):
                    route(bits, cell, 8*(cell//2)+cell%2)
                simulate(bits, {cell: (None, 1) for cell in range(8)}, observed=tuple(range(8)))

            # Row relocation preserves combinational and sequential maps.
            left, right = blank(), blank()
            for cell in (0, 4):
                route(left, cell, 8*(cell//2), 0)
                route(right, cell, 8*(cell//2)+7, 0)
            write(left, 'left.jed')
            write(right, 'right.jed')
            args = ['-u', library, '-d', name]
            assert '1 used inputs' in run('jedcompare', [*args, 'left.jed', 'right.jed'])
            for cell in (0, 4):
                left[1280+cell] = right[1280+cell] = 0
            write(left, 'left.jed')
            write(right, 'right.jed')
            listing = run('jedcompare', [*args, '--list-state', 'left.jed'])
            assert set(re.findall(r'^(L\d+)=X$', listing, re.M)) == {f'L{mapping[OUTPUTS[c]]}' for c in (0, 4)}
            unknown = run('jedcompare', [*args, '--sequential', 'left.jed', 'right.jed'], 2)
            assert 'inconclusive:' in unknown
            for preload in (','.join(f'L{mapping[OUTPUTS[c]]}=0' for c in (0, 4)),
                            ','.join(f'L{mapping[OUTPUTS[c]]}=s{c}' for c in (0, 4))):
                proof = run('jedcompare', [*args, '--sequential', '--preload-left', preload,
                                          '--preload-right', preload, 'left.jed', 'right.jed'])
                assert 'Equivalent:' in proof and '3 used inputs' in proof, proof
                if '=s' in preload:
                    assert '4 initial assignments' in proof
            right[40*7:40*8] = [1]*40
            right[40*7+1] = 0
            write(right, 'right.jed')
            known = ','.join(f'L{mapping[OUTPUTS[c]]}=0' for c in (0, 4))
            assert 'Not equivalent:' in run('jedcompare', [*args, '--sequential', '--preload-left', known,
                '--preload-right', known, 'left.jed', 'right.jed'], 1)

            # Package and QF failures are strict comparison controls. The
            # interactive simulator separately permits an explicit QP override.
            (work / 'test.si').write_text('')
            for size in (1351, 1353):
                write((blank()+[0])[:size])
                run('jedcompare', [*args, 'test.jed', 'test.jed'], 2)
            write(blank(), qp=24 if pins == 28 else 28)
            run('jedcompare', ['-u', library, 'test.jed', 'test.jed'], 2)
            for unsupported in ('p1020g8other', None):
                write(blank(), mnemonic=unsupported)
                run('jedcompare', ['-u', library, 'test.jed', 'test.jed'], 2)
            entries = catalog.entries(library.read_bytes())
            original = next(e['image'] for e in entries if e['name'] == name)
            rows = catalog.records(original)
            rows[3][0][8] = 24 if pins == 28 else 28
            malformed = work / 'malformed.dl'
            malformed.write_bytes(catalog.pack_library([dict(name=name, image=binary.image(rows))]))
            write(blank())
            run('jedcompare', ['-u', malformed, '-d', name, 'test.jed', 'test.jed'], 2)
    print(f'PASS: {maps} independent ECL G8 maps, {checks} checks')


if __name__ == '__main__':
    main()
