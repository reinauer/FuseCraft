#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit simple PAL hardware descriptions and independently exercise the maps."""
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import model, syntax
from devlang.compare import canonical, compare_libraries, images, u16
from defects import fuses

# Populated input pairs and output sums in MMI's PAL diagrams, packed into
# JEDEC order. Keep the oracle independent of the hardware model/backend.
GEOMETRY = {
    10: ([2, 1, 3, 4, 5, 6, 7, 8, 9, 11], [(19 - i, 2 * i, 2) for i in range(8)]),
    12: ([2, 1, 3, 19, 4, 5, 6, 7, 8, 12, 9, 11],
         [(18, 0, 4), (17, 4, 2), (16, 6, 2), (15, 8, 2), (14, 10, 2), (13, 12, 4)]),
    14: ([2, 1, 3, 19, 4, 18, 5, 6, 7, 13, 8, 12, 9, 11], [(17 - i, 4 * i, 4) for i in range(4)]),
    16: ([2, 1, 3, 19, 4, 18, 5, 17, 6, 14, 7, 13, 8, 12, 9, 11], [(16, 0, 8), (15, 8, 8)]),
}


def jed(bits, device='', pins=20):
    heading = f'Device {device}\n' if device else ''
    return f'\x02\n{heading}*QF{len(bits)}*QP{pins}*F0*L0 ' + ''.join(map(str, bits)) + '*\x03'


def audit(new, old, name, inputs, cells):
    a, changes = canonical(new, repairs=False, family='pal_simple')
    b, old_changes = canonical(old, repairs=False, family='pal_simple')
    assert not changes
    assert old_changes == {'inactive PAL_SIMPLE PROM operands': 1,
                           'compatibility metadata: attribute_20': 1,
                           'compatibility metadata: legacy_width': len(cells),
                           'empty fitter argument records': 1}
    # A fresh description has revision 1; the term workspace starts with
    # the number of physical products instead of an arbitrary spare pool.
    assert u16(b[3][0], 0) == (9 if name == 'p12h6' else 7)
    struct.pack_into('<H', b[3][0], 0, 1)
    assert u16(b[3][0], 37) == 40
    struct.pack_into('<H', b[3][0], 37, 16)
    if len(inputs) == 16:
        assert u16(b[3][0], 41) == 20
        struct.pack_into('<H', b[3][0], 41, 19)
    # IDs and record order are compiler bookkeeping, not fuse coordinates.
    old_lines = [u16(r, 0) for r in b[6]]
    assert old_lines == (list(range(1, 16)) + [17, 18, 19] if len(inputs) == 16
                         else list(range(1, len(inputs) + 3)))
    b[6].sort(key=lambda r: u16(r, 2))
    for line, row in enumerate(b[6], 1):
        struct.pack_into('<H', row, 0, line)
    if name == 'p14h4':
        for row in b[7]:
            if row[4] == 14:
                assert row[5] == 1
                row[5] = 2  # Array annotation agrees with its active-high output.
    # The plot program is generated from products; actual labels, addresses
    # and every printed fuse are checked through cupl below.
    a[8] = b[8] = []
    assert a == b, name


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    source = (ROOT / 'devices/families/pal_simple.dev').read_text()
    models = {m['mnemonic']: m for m in model.models(syntax.parse(source))}
    generated_data = devcompile.compile_text(source)
    generated = images(generated_data)
    original_data = devcompile.compile_directory(ROOT / 'devices', list(models), hardware=False)
    original = images(original_data)
    report = compare_libraries(generated_data, original_data)
    assert set(report) == set(models)
    for name, comparison in report.items():
        # Public comparison reports the deliberate changes, leaving the
        # reviewed field-by-field audit below to establish their meaning.
        assert not comparison['canonical_equal'] and not comparison['compatibility_equal']
        assert {d['section'] for d in comparison['differences']} == (
            {'attributes', 'fuse_plot'} | ({'pins'} if name not in ('p12l6', 'p14l4', 'p14h4') else set()) |
            ({'nodes'} if name == 'p14h4' else set()))
    for before, after in [('output_polarity = active_low', 'output_polarity = selectable'),
                          ('ground = 10', 'ground = 9'), ('columns = 20', 'columns = 22'),
                          ('fuses = 320', 'fuses = 321'), ('high = 2 ', 'high = 0 '),
                          ('first_row = 2 terms = 2', 'first_row = 1 terms = 2'),
                          ('first_row = 14 terms = 2', 'first_row = 14 terms = 1'),
                          ('pin = 19 first_row', 'pin = 18 first_row'),
                          ('enable = always', 'enable = product(logic, 0)'),
                          ('source = sum', 'source = state.q')]:
        assert before in source
        try:
            devcompile.compile_text(source.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(f'accepted invalid description: {after}')
    checks, designs, raw_maps = 0, 0, 0
    with tempfile.TemporaryDirectory(prefix='devpal-simple-') as tmp:
        root = Path(tmp)
        catalog = root / 'catalog.dl'
        catalog.write_bytes(original_data)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def vectors(work, order, rows):
            (work / 'test.si').write_text('ORDER:' + ','.join(order) + ';\nVECTORS:\n' +
                                         '\n'.join(rows) + '\n')

        for name, h in models.items():
            width = int(name[1:3]) * 2
            inputs, cells = GEOMETRY[width // 2]
            low = int(name[3] == 'l')
            assert set(h['fuse_owners']) == set(range(16 * width))
            audit(generated[name], original[name], name, inputs, cells)
            work = root / name
            work.mkdir()
            loaded = work / 'loaded.image'
            run('devlib_read_test', [library, name, loaded], work)
            assert loaded.read_bytes() == images(library.read_bytes())[name]
            outputs = [f'{"!" if low else ""}q{pin}' for pin, _, _ in cells]
            # Every input, each literal polarity and every output sum.
            for column, pin in enumerate(inputs):
                for invert in (0, 1):
                    body = f'Name test; Device {name}; pin {pin}=a;\n'
                    for output, (p, _, _) in zip(outputs, cells):
                        body += f'pin {p}={output}; q{p}={"!" if invert else ""}a;\n'
                    (work / 'test.pld').write_text(body)
                    run('cupl', ['-jafm0', 'test.pld'], work)
                    bits = fuses(work / 'test.jed')
                    expected = [0] * (width * 16)
                    for _, row, _ in cells:
                        expected[row * width:(row + 1) * width] = [1] * width
                        expected[row * width + 2 * column + invert] = 0
                    assert bits == expected, (name, pin, invert)
                    rows = [str(a) + 'LH'[a ^ invert ^ low] * len(cells) for a in (0, 1, 0)]
                    vectors(work, ['a', *outputs], rows)
                    run('csim', ['-l', 'test'], work)
                    run('csim', ['-fl', 'test'], work)
                    reference = work / 'reference'
                    reference.mkdir(exist_ok=True)
                    (reference / 'test.pld').write_text(body)
                    run('cupl', ['-jam0', '-u', catalog, 'test.pld'], reference)
                    assert fuses(reference / 'test.jed') == bits
                    designs += 1
            # Check plot output for all addresses, labels and fuse characters.
            plot = (work / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
            printed = re.findall(r'(?:(?:Pin #(\d+))\s+)?(\d{5})\s+([x-]+)', plot)
            assert len(printed) == 16
            starts = {r * width: p for p, r, _ in cells}
            for row, (label, addr, chars) in enumerate(printed):
                assert int(addr) == row * width
                assert label == (str(starts[int(addr)]) if int(addr) in starts else '')
                assert chars == ''.join('x-'[b] for b in bits[row * width:(row + 1) * width])
            # A JEDEC device heading must work without a source or ABS file.
            (work / 'test.pld').unlink()
            (work / 'test.abs').unlink()
            vectors(work, [f'P{pin}', *(f'P{p}' for p, _, _ in cells)], rows)
            run('csim', ['-fl', 'test'], work)
            # Handwritten maps test every physical row, including rows the
            # compiler need not use in a single-literal equation.
            for row in range(16):
                column, invert = row % len(inputs), row % 2
                bits = [0] * (width * 16)
                bits[row * width:(row + 1) * width] = [1] * width
                bits[row * width + 2 * column + invert] = 0
                (work / 'test.jed').write_text(jed(bits))
                rows = [str(a) + ''.join('LH'[(a ^ invert if start <= row < start + count else 0) ^ low]
                                         for _, start, count in cells) for a in (0, 1, 0)]
                vectors(work, [f'P{inputs[column]}', *(f'P{p}' for p, _, _ in cells)], rows)
                run('csim', ['-fl', name, 'test'], work)
                run('csim', ['-fl', '-u', catalog, name, 'test'], work)
                raw_maps += 1
            assert 'require a device name' in run('csim', ['-fl', 'test'], work, 1)
            bad = rows.copy()
            bad[0] = bad[0][:-1] + ('L' if bad[0][-1] == 'H' else 'H')
            vectors(work, [f'P{inputs[column]}', *(f'P{p}' for p, _, _ in cells)], bad)
            assert 'user expected' in run('csim', ['-fl', name, 'test'], work, 1)
            # Equivalent different covers: a versus a*b + a*!b. Check the
            # counterexample path and constant empty/tautological sums too.
            base, redundant, opposite = ([0] * (width * 16) for _ in range(3))
            for _, row, _ in cells:
                for target, r, literals in [(base, row, [0]), (redundant, row, [0, 2]),
                                             (redundant, row + 1, [0, 3]), (opposite, row, [1])]:
                    target[r * width:(r + 1) * width] = [1] * width
                    for col in literals:
                        target[r * width + col] = 0
            for label, bits in [('base', base), ('redundant', redundant), ('opposite', opposite)]:
                (work / f'{label}.jed').write_text(jed(bits, name))
            assert 'Equivalent:' in run('jedcompare', ['base.jed', 'redundant.jed'], work)
            assert 'Not equivalent:' in run('jedcompare', ['base.jed', 'opposite.jed'], work, 1)
            for value in (0, 1):
                bits = [0] * (width * 16)
                for _, row, _ in cells:
                    bits[row * width:(row + 1) * width] = [value] * width
                (work / 'test.jed').write_text(jed(bits))
                vectors(work, [f'P{p}' for p, _, _ in cells], ['LH'[value ^ low] * len(cells)])
                run('csim', ['-fl', name, 'test'], work)
                assert 'Equivalent:' in run('jedcompare', ['-d', name, 'test.jed', 'test.jed'], work)
            assert 'require a device name' in run('jedcompare', ['test.jed', 'test.jed'], work, 2)
            # Fill each sum to capacity with independent minterms. One extra
            # minterm on the first output must fail instead of spilling rows.
            body = f'Name test; Device {name};\n' + ''.join(f'pin {inputs[i]}=a{i};\n' for i in range(4))
            terms = [' & '.join(('' if value >> bit & 1 else '!') + f'a{bit}' for bit in range(4))
                     for value in range(16)]
            for output, (p, _, count) in zip(outputs, cells):
                body += f'pin {p}={output}; q{p}=' + ' # '.join(terms[:count]) + ';\n'
            (work / 'test.pld').write_text(body)
            run('cupl', ['-jam0', 'test.pld'], work)
            bits = fuses(work / 'test.jed')
            expected = [1] * (width * 16)
            for _, start, count in cells:
                for term in range(count):
                    for bit in range(4):
                        expected[(start + term) * width + 2 * bit + (0 if term >> bit & 1 else 1)] = 0
            assert bits == expected
            rows = [''.join(str(value >> bit & 1) for bit in range(4)) +
                    ''.join('LH'[(value < count) ^ low] for _, _, count in cells) for value in range(16)]
            vectors(work, [*(f'a{i}' for i in range(4)), *outputs], rows)
            run('csim', ['-l', 'test'], work)
            run('csim', ['-fl', 'test'], work)
            needle = ' # '.join(terms[:cells[0][2]]) + ';'
            (work / 'test.pld').write_text(body.replace(needle, ' # '.join(terms[:cells[0][2] + 1]) + ';', 1))
            overflow = run('cupl', ['-jm0', 'test.pld'], work, 1)
            assert 'product terms' in overflow.lower(), overflow
    print(f'PASS: eight simple PALs, {designs} literal designs, {raw_maps} independent maps, {checks} tool checks')


if __name__ == '__main__':
    main()
