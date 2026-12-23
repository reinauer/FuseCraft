#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Shared PAL hardware models against independent geometry and native tools."""
import copy
import hashlib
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
from devlang import binary, catalog, model, syntax
from devlang.compare import canonical, images, u16
from csim_pal_sharing import geometry as sharing
from csim_pal_steering import geometry as steering
from defects import fuses

NAMES = tuple(f'p{size}{suffix}{package}' for size in (16, 20)
              for suffix in ('sp8', 'rsp4', 'rsp6', 'rsp8')
              for package in (('',) if size == 16 else ('', 'lcc'))) + tuple(
    f'p20{suffix}{package}' for suffix in ('s10', 'rs4', 'rs8', 'rs10')
    for package in ('', 'lcc', 'mlcc'))

# The old plot programs are intentionally replaced. Check their exact
# contents before excluding them from the independently reviewed deltas.
PLOT_HASHES = {
    'p16sp8': '21e612962cc3433934f13328dd57fd55683be0f180de7bece2e99131171d9a41',
    'p16rsp4': '436bc9217fc9f6c44b924caf7bcc4ed15b090fbe4cadaeceddc4127eb1cf16a8',
    'p16rsp6': '79e56fc1dff412181e578eca4948666016000bc9eb4b30ea39d6a0c60ec4c5ce',
    'p16rsp8': '38e2b2160ad59c48056ad9461fd430b1ea3d61498a74c90ebacb964dfa1551d0',
    'p20sp8': '11adfaac44ea0b5759a3900fce4ac7afda971a96e7f1fc86ecc77fba1a483b16',
    'p20sp8lcc': 'c736b6ed036391aa601a4418c604d1168e38ff968bde724213a55a16c41b056e',
    'p20rsp4': '8d04a1af5b8d0a11f478b70f224c3c8a9e92cb2ca6788fc53ca5ad8e8d5ee368',
    'p20rsp4lcc': '989526708b545ff19bb9183fcf894b877e160c15089c79aa68262b634415c936',
    'p20rsp6': 'fa6024a05e1a334f042c3af047d4813a68b0b1c8a9b7dd19a878cb30dd0dc214',
    'p20rsp6lcc': '8286ffe0d9e3404cc26289d2533c9ae5c3da0cbc5678cf8d14f87e8248b1f528',
    'p20rsp8': '7232a9e22090b3b83b01f4967b7bfe30ef68c61de98bd257f91241d55dd09cb0',
    'p20rsp8lcc': 'bd72cc3013aac3fdd6110491594819290800c57024ed1469d562a18ff5a38bc2',
    'p20s10': 'ff68420762a7745d727ad994ffa502b2e6004f3968894b46b1cabd575df21056',
    'p20s10lcc': '5e9833e13bdbdf7f461321a357b0318997d5a5a517c165d6f7a51acadef255b8',
    'p20s10mlcc': '740784c99d06b9a3397c019fa83ae0602126bf4f5b9b71ed9a4ea806f3e0d030',
    'p20rs4': '54e6a4cdcce430d87e44a129883d6f2425b4e43121ef61802209378d7cf88d93',
    'p20rs4lcc': 'ca3a9d634958f417ac1e2f99cc1f6875f5d799512e2f3186aa7428a2f0b21e6f',
    'p20rs4mlcc': '959a297ce722cef256afae7fb97f9d7b122e16c80a59d175450497c6cbe144df',
    'p20rs8': 'fb1acf97223b5d1e987e90987d50a7d978330a6c52ff6e2ece8f40259721168d',
    'p20rs8lcc': 'abc2d12ddf0edbf36f7db4c9de542d0c65200fd462cdf415929ac7d76902d6a0',
    'p20rs8mlcc': '3b1528319e7d453506e078856462b0b2c55380167724ad065b84ec0ef6b6a65e',
    'p20rs10': 'fb1acf97223b5d1e987e90987d50a7d978330a6c52ff6e2ece8f40259721168d',
    'p20rs10lcc': 'abc2d12ddf0edbf36f7db4c9de542d0c65200fd462cdf415929ac7d76902d6a0',
    'p20rs10mlcc': '3b1528319e7d453506e078856462b0b2c55380167724ad065b84ec0ef6b6a65e',
}


def geometry(name):
    m = re.fullmatch(r'p(16|20)(sp8|rsp[468]|s10|rs(?:4|8|10))(mlcc|lcc)?', name)
    size, kind, package = int(m[1]), m[2], m[3] or ''
    regs = int(kind[3:] if kind.startswith('rsp') else kind[2:]) if kind.startswith('r') else 0
    if 'sp' in kind:
        cols, outputs, ck, oe, pins, registered, width, routes, data, enables, count = sharing(size, regs, package)
    else:
        cols, outputs, ck, oe, pins, registered, data, enables, routes, count = steering(regs, package)
        width = 40
    return cols, outputs, ck, oe, pins, registered, width, routes, data, enables, count


def audit(new, old, name):
    a, _ = canonical(new, repairs=False, family='pal_shared')
    b, _ = canonical(old, repairs=False, family='pal_shared')
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == PLOT_HASHES[name]
    shared = 'sp' in name
    regs = u16(b[3][0], 25)
    package = 'mlcc' if name.endswith('mlcc') else 'lcc' if name.endswith('lcc') else ''
    old_revision = 1 if shared else 17 if not regs else 21 if regs == 4 else 19
    if package == 'mlcc' and regs:
        old_revision += 1
    assert u16(b[3][0], 0) == old_revision
    struct.pack_into('<H', b[3][0], 0, 1)
    assert u16(b[3][0], 37) == (90 if not shared and not regs else 70)
    struct.pack_into('<H', b[3][0], 37, 64 if shared else 80)
    if not shared and regs == 4:
        assert u16(b[3][0], 39) == 14
        struct.pack_into('<H', b[3][0], 39, 13)
    if package == 'mlcc':
        assert b[3][0][2] == 14
        b[3][0][2] = 15
    if name in ('p20rsp8', 'p20rsp8lcc'):
        before, after = (16, 15) if not package else (19, 18)
        for i in (8, 17):
            assert u16(b[10][i], 0) == 4 and u16(b[10][i], 2) == before
            struct.pack_into('<H', b[10][i], 2, after)
    # Independent exact guard repairs: RS8 pin 21, RS10 pin 18 and bank
    # 5's pin 16. These records reject plain assignments to D-only cells.
    if not shared and regs in (8, 10):
        _, outputs, *_ = geometry(name)
        repairs = [(11, 3, outputs[1], 3, outputs[2])] if regs == 8 else [
            (28, 4, outputs[7], 5, outputs[7])]
        if regs == 10 and package != 'mlcc':
            repairs.append((21, 4, outputs[6], 4, outputs[5]))
        for index, old_array, old_pin, new_array, new_pin in repairs:
            assert b[7][index] == bytearray(binary.record(39, binary.NODE_FIELDS,
                dict(array=old_array, pin=old_pin, sharing=2)))
            struct.pack_into('<HH', b[7][index], 0, new_array, new_pin)
    a[8] = b[8] = []
    assert a == b, (name, [(i, len(x), len(y)) for i, (x, y) in enumerate(zip(a, b)) if x != y])


def check_plot(text, bits, outputs):
    plot = text.split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
    assert [int(p) for p in re.findall(r'Pin #(\d+)', plot)] == outputs
    seen = set()
    for address, chars in re.findall(r'\b(\d{5})\s+(?:(?:Pol|OE|Unused)\s*)?([x-]+)', plot):
        first = int(address)
        assert chars == ''.join('x-'[b] for b in bits[first:first + len(chars)]), (address, chars)
        assigned = set(range(first, first + len(chars)))
        assert not seen & assigned, address
        seen.update(assigned)
    assert seen == set(range(len(bits))), (len(seen), len(bits), sorted(set(range(len(bits))) - seen)[:10])


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    source = (ROOT / 'devices/families/pal_shared.dev').read_text()
    models = {h['mnemonic']: h for h in model.models(syntax.parse(source))}
    standalone_data = devcompile.compile_text(source)
    standalone = images(standalone_data)
    old_data = devcompile.compile_directory(ROOT / 'devices', NAMES, hardware=False)
    old = images(old_data)
    default = images(library.read_bytes())
    assert set(models) == set(standalone) == set(old) == set(NAMES)
    for name, h in models.items():
        cols, outputs, ck, oe, pins, registered, width, routes, data, enables, count = geometry(name)
        physical = h['package'].number
        assert [physical(p) for p in h['sources']] == cols
        assert [physical(p) for p in h['outputs']] == outputs
        assert h['array'].columns == width and h['package'].pins == pins
        assert physical(h['clock']) == ck and physical(h['enable']) == oe
        assert set(h['fuse_owners']) == set(range(3338 if name == 'p20rs4mlcc' else count))
        for i, pin in enumerate(h['outputs']):
            c = h['cells'][pin]
            assert c['registered'] == (i in registered)
            assert c['polarity'].positions == (width * h['array'].rows + i,)
            assert (c['enable'].first_row if c['enable'] else None) == enables.get(i)
            bank = next(b for b in h['banks'] if c in b['cells'])
            assert list(range(bank['products'].first_row, bank['products'].first_row + bank['products'].count)) == data[i]
            if bank['routing']:
                for row in data[i]:
                    assert bank['routing'].first_fuse + 2 * (row - data[i][0]) == routes[row][0]
        audit(standalone[name], old[name], name)
        assert default[name] == catalog.preserve_compatibility(standalone[name], old[name])
        # Reordered metadata and distinctive values must follow identities,
        # including repaired guards, without entering the hardware model.
        original = catalog.records(old[name])
        keys = {(u16(r, 0), 0 if r[4] == 14 else u16(r, 2), r[4]) for r in original[7]}
        values = {k: (13 + 7 * i) % 256 for i, k in enumerate(sorted(keys))}
        for r in original[7]:
            r[26] = values[(u16(r, 0), 0 if r[4] == 14 else u16(r, 2), r[4])]
        original[7].reverse()
        sentinels = binary.image(original)
        attached = catalog.preserve_compatibility(standalone[name], sentinels)
        expected_widths = dict(values)
        _, physical_outputs, *_ = geometry(name)
        regs = u16(original[3][0], 25)
        mappings = []
        if 'sp' not in name and regs == 8:
            mappings = [((3, physical_outputs[1], 0), (3, physical_outputs[2], 0))]
        elif 'sp' not in name and regs == 10:
            mappings = [((4, physical_outputs[7], 0), (5, physical_outputs[7], 0))]
            if not name.endswith('mlcc'):
                mappings.append(((4, physical_outputs[6], 0), (4, physical_outputs[5], 0)))
        for before, after in mappings:
            expected_widths[after] = expected_widths[before]
        for row in catalog.records(attached)[7]:
            key = u16(row, 0), 0 if row[4] == 14 else u16(row, 2), row[4]
            assert row[26] == expected_widths[key], (name, key)
        assert catalog.preserve_compatibility(attached, sentinels) == attached
        if 'rs8' in name or 'rs10' in name:
            missing = catalog.records(standalone[name])
            guard = next(r for r in missing[7] if r[36] == 2)
            struct.pack_into('<H', guard, 2, 99)
            try:
                catalog.preserve_compatibility(binary.image(missing), sentinels)
            except syntax.Error:
                pass
            else:
                raise AssertionError('unreviewed guard identity accepted')
    for before, after in [
            ('normal = 1 inverted = 0', 'normal = 0 inverted = 0'),
            ('connected = 0 disconnected = 1', 'connected = 1 disconnected = 0'),
            ('source = not(state.q)', 'source = state.q'),
            ('data = xor(sum, polarity)', 'data = sum'),
            ('edge = rising', 'edge = falling'),
            ('source = pin_level(pin)', 'source = sum'),
            ('power_up = unknown', 'power_up = high'),
            ('routing = shared', 'routing = guessed'),
            ('fuses = 2168', 'fuses = 2169'),
            ('products = rows(logic, 1, 14)', 'products = rows(logic, 0, 14)'),
            ('outputs = [19, 18]', 'outputs = [19, 19]'),
            ('first_fuse = 2056', 'first_fuse = 2055'),
            ('enable_row = 15', 'enable_row = 14'),
            ('physical = [2, 3, 4', 'physical = [3, 3, 4'),
            ('first_fuse = 3330 count = 8', 'first_fuse = 3329 count = 9')]:
        assert before in source, before
        try:
            devcompile.compile_text(source.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(f'invalid model accepted: {after}')
    checks = designs = banks_checked = 0
    with tempfile.TemporaryDirectory(prefix='devpal-shared-') as temp:
        root = Path(temp)
        archive, explicit = root / 'archive.dl', root / 'model.dl'
        archive.write_bytes(old_data)
        explicit.write_bytes(standalone_data)
        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr
        for name in NAMES:
            cols, outputs, ck, oe, pins, registered, width, routes, data, enables, count = geometry(name)
            inputs = [p for p in cols if p not in outputs]
            a, b = inputs[:2]
            work = root / name
            work.mkdir()
            loaded = work / 'image'
            run('devlib_read_test', [library, name, loaded], work)
            assert loaded.read_bytes() == default[name], name
            for inverse in (False, True):
                body = f'Name test; Device {name}; pin {a}=a; pin {b}=b;'
                if registered:
                    body += f'pin {ck}=clk; pin {oe}=disable;'
                for i, pin in enumerate(outputs):
                    body += f'pin {pin}={"!" if inverse else ""}q{i};q{i}{".d" if i in registered else ""}=a $ b;'
                maps = []
                for label, lib in [('default', library), ('model', explicit), ('archive', archive)]:
                    d = work / label
                    d.mkdir(exist_ok=True)
                    (d / 'test.pld').write_text(body.replace(';', ';\n'))
                    run('cupl', ['-jafm0', '-u', lib, 'test.pld'], d)
                    maps.append(fuses(d / 'test.jed'))
                    if label != 'archive':
                        check_plot((d / 'test.doc').read_text(), maps[-1], outputs)
                    order = (['clk', 'disable'] if registered else []) + ['a', 'b'] + [f'q{i}' for i in range(len(outputs))]
                    vectors = [('C0' if registered else '') + f'{x}{y}' + 'LH'[x ^ y] * len(outputs)
                               for x, y in ((0, 0), (0, 1), (1, 1), (1, 0))]
                    (d / 'test.si').write_text('ORDER:' + ','.join(order) + ';\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                    run('csim', ['-l', '-u', lib, 'test'], d)
                    run('csim', ['-fl', '-u', lib, 'test'], d)
                    designs += 1
                assert maps[0] == maps[1] == maps[2], name
            # Fill each bank, including both destinations. Shared banks
            # can reuse identical terms; exclusive banks divide the rows.
            seen_banks = set()
            for i in range(len(outputs)):
                allocation = tuple(data[i])
                if allocation in seen_banks:
                    continue
                seen_banks.add(allocation)
                destinations = [j for j in range(len(outputs)) if data[j] == data[i]]
                capacity = len(allocation)
                terms = [' & '.join(('' if value >> bit & 1 else '!') + f'a{bit}'
                                    for bit in range(5)) for value in range(32)]
                base = f'Name test; Device {name};\n' + ''.join(
                    f'pin {pin}=a{bit};\n' for bit, pin in enumerate(inputs[:5]))
                if registered:
                    base += f'pin {ck}=clk; pin {oe}=disable;\n'
                for j in destinations:
                    base += f'pin {outputs[j]}=q{j};\n'
                covers = ([list(range(capacity)) for j in destinations] if 'sp' in name else
                          [list(range(k * capacity // len(destinations),
                                      (k + 1) * capacity // len(destinations)))
                           for k in range(len(destinations))])
                def equations(covers):
                    return base + ''.join(f'q{j}{".d" if j in registered else ""}=' +
                        ' #\n'.join(terms[v] for v in cover) + ';\n'
                        for j, cover in zip(destinations, covers))
                mapped = []
                for lib in (explicit, archive):
                    (work / 'test.pld').write_text(equations(covers))
                    run('cupl', ['-jam0', '-u', lib, 'test.pld'], work)
                    mapped.append(fuses(work / 'test.jed'))
                    order = (['clk', 'disable'] if registered else []) + [f'a{b}' for b in range(5)]
                    order += [f'q{j}' for j in destinations]
                    vectors = [('C0' if registered else '') + ''.join(str(v >> b & 1) for b in range(5)) +
                               ''.join('LH'[v in cover] for cover in covers) for v in range(32)]
                    (work / 'test.si').write_text('ORDER:' + ','.join(order) + ';\nVECTORS:\n' +
                                                  '\n'.join(vectors) + '\n')
                    run('csim', ['-fl', '-u', lib, 'test'], work)
                assert mapped[0] == mapped[1], (name, i, 'capacity')
                banks_checked += 1
                too_many = copy.deepcopy(covers)
                too_many[0].append(capacity)
                (work / 'test.pld').write_text(equations(too_many))
                assert 'product terms' in run('cupl', ['-jm0', '-u', explicit, 'test.pld'], work, 1).lower()
            # Every D-only output must reject a combinational assignment,
            # including the guards with corrected archival identities.
            for i in sorted(registered):
                (work / 'test.pld').write_text(f'Name test; Device {name}; pin {a}=a; pin {outputs[i]}=q; q=a;')
                assert 'invalid output' in run('cupl', ['-jm0', 'test.pld'], work, 1)
    print(f'PASS: 24 shared PAL models, {designs} matching native designs, '
          f'{banks_checked} capacity boundaries, complete plots, {checks} checks')


if __name__ == '__main__':
    main()
