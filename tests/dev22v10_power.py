#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit 22V10 CP descriptions and JEDEC power-down behavior."""
from collections import Counter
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
from devlang.compare import canonical, images, u16
from defects import fuses


def jed(bits, pins):
    return f'\x02\n*QF{len(bits)}*QP{pins}*F0*L0 ' + ''.join(map(str, bits)) + '*\x03'


def audit(new, old, lcc):
    a, changes = canonical(new, repairs=False, family='gal22v10')
    b, _ = canonical(old, family='gal22v10')
    assert not changes
    if lcc:
        # Reserve PD's array columns and clear irrelevant NC extensions.
        pd = b[6][3]
        assert (u16(pd, 2), pd[4], pd[5], pd[7], pd[8]) == (5, 40, 25, 12, 13)
        pd[7:9] = bytes(2)
        for p in b[6][-4:]:
            assert u16(p, 2) in (1, 8, 15, 22) and p[4:6] == bytes([40, 19])
            p[4] = 0
        assert not b[9]
        b[9] = [bytearray(struct.pack('<IIB', 5892, 5892, 1))]
        # Reset and preset are shared products, independent of record order.
        assert len(b[10]) == 81
        for c in b[10]:
            group = u16(c, 7)
            if 12 <= group <= 21:
                assert c[5] in (1, 7)
                struct.pack_into('<H', c, 7, 12)
            elif 22 <= group <= 31:
                assert c[5] in (1, 3)
                struct.pack_into('<H', c, 7, 13)
        assert Counter(map(bytes, a[10])) == Counter(map(bytes, b[10]))
        b[10] = a[10]
        # Plot labels are checked against every physical row below.
        a[8] = b[8] = []
    assert a == b


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    source = (ROOT / 'devices/families/gal22v10.dev').read_text()
    names = ('g22v10cp', 'g22v10cplcc')
    generated = devcompile.compile_text(source, devices=names)
    original = devcompile.compile_directory(ROOT / 'devices', names, hardware=False)
    models = {m['mnemonic']: m for m in model.models(syntax.parse(source))}
    for n, data in images(generated).items():
        audit(data, images(original)[n], n.endswith('lcc'))
        assert set(models[n]['fuse_owners']) == set(range(5893))
    for before, after in [('fuse = 5892', 'fuse = 5891'), ('control = pin(4)', 'control = pin(3)'),
                          ('fuses = 5893', 'fuses = 5892'), ('pin_controlled = 1', 'pin_controlled = 0')]:
        try:
            devcompile.compile_text(source.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(f'accepted invalid power-down description: {after}')
    checks = 0
    with tempfile.TemporaryDirectory(prefix='dev22v10-power-') as tmp:
        root = Path(tmp)
        catalog = root / 'catalog.dl'
        # Include normal views for inference when the option fuse is clear.
        catalog.write_bytes(devcompile.compile_directory(ROOT / 'devices',
                            [*names, 'g22v10', 'g22v10lcc'], hardware=False))

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=120 if tool == 'jedcompare' else 30)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def vectors(work, order, rows):
            (work / 'test.si').write_text('ORDER:' + order + ';\nVECTORS:\n' + '\n'.join(rows) + '\n')

        for name in names:
            h = models[name]
            p = h['package'].number
            for i, cell in enumerate(h['cells']):
                out = p(cell['pin'])
                for registered in (False, True):
                    for low in (0, 1):
                        work = root / f'{name}-{out}-{registered}-{low}'
                        work.mkdir()
                        q = '!q' if low else 'q'
                        body = (f'Name test; Device {name}; pin {p(1)}=clk; pin {p(2)}=a; '
                                f'pin {p(6)}=en; pin {p(7)}=rst; pin {p(8)}=pre; pin {out}={q}; '
                                f'q{".d" if registered else ""}=a; q.oe=en; ')
                        if registered:
                            body += 'q.ar=rst; q.sp=pre;'
                        (work / 'test.pld').write_text(body)
                        run('cupl', ['-jaxm1', 'test.pld'], work)
                        bits = fuses(work / 'test.jed')
                        assert len(bits) == 5893 and bits[-1] == 1
                        assert bits[5808 + 2 * i:5810 + 2 * i] == [1 - low, int(not registered)]
                        samples = [('0', 0, 0, 1, 0, 0), ('C', 1, 0, 1, 0, 0),
                                   ('C', 0, 1, 0, 1, 1), ('0', 0, 1, 0, 1, 0),
                                   ('0', 0, 0, 1, 0, 0), ('C', 0, 0, 1, 0, 1),
                                   ('C', 1, 1, 0, 1, 0), ('0', 0, 0, 0, 0, 0),
                                   ('C', 1, 1, 1, 0, 0), ('0', 0, 0, 1, 1, 0),
                                   ('C', 1, 0, 1, 0, 0), ('C', 0, 0, 1, 0, 0)]
                        state, held, rows = 0, 'X', []
                        for ck, a, pd, en, rst, pre in samples:
                            if not pd:
                                if registered:
                                    if rst:
                                        state = 0
                                    elif ck == 'C':
                                        state = 1 if pre else a
                                else:
                                    state = a
                                held = 'LH'[state ^ low] if en else 'Z'
                            rows.append(f'{ck}{a}{pd}{en}{rst}{pre}{held}')
                        named = f'clk,a,P{p(4)},en,rst,pre,{q}'
                        numbered = ','.join(f'P{n}' for n in (p(1), p(2), p(4), p(6), p(7), p(8), out))
                        # ABS has source symbols only; PD is a reserved pin
                        # with no source declaration. Check awake behavior in
                        # ABS and power-down through JEDEC's physical pin view.
                        awake = [r[:2] + r[3:] for r in rows if r[2] == '0']
                        vectors(work, f'clk,a,en,rst,pre,{q}', awake)
                        run('csim', ['-l', 'test'], work)
                        vectors(work, named, rows)
                        run('csim', ['-fl', 'test'], work)
                        wrong = rows.copy()
                        wrong[2] = wrong[2][:-1] + 'LH'[int(wrong[2][-1] != 'H')]
                        vectors(work, named, wrong)
                        assert 'user expected' in run('csim', ['-fl', 'test'], work, 1)
                        # Compare independent catalog compilation. PLCC lacks
                        # the PD initializer; all other emitted fuses agree.
                        reference = work / 'reference'
                        reference.mkdir()
                        (reference / 'test.pld').write_text(body)
                        run('cupl', ['-jaxm1', '-u', catalog, 'test.pld'], reference)
                        old_bits = fuses(reference / 'test.jed')
                        assert old_bits[:-1] == bits[:-1]
                        assert old_bits[-1] == int(not name.endswith('lcc'))
                        # Inference and catalog decoding must honor the map,
                        # without source names, ABS state or a device note.
                        (work / 'test.pld').unlink()
                        (work / 'test.abs').unlink()
                        (work / 'test.jed').write_text(jed(bits, h['package'].pins))
                        vectors(work, numbered, rows)
                        for options in ([], ['-u', catalog]):
                            run('csim', ['-fl', *options, 'test'], work)
                        if i:
                            continue
                        assert 'stateful design' in run('jedcompare', ['test.jed', 'test.jed'], work, 2)
                        assert 'Equivalent:' in run('jedcompare', ['--sequential', 'test.jed', 'test.jed'], work)
                        changed = bits.copy()
                        changed[5808] ^= 1
                        (work / 'different.jed').write_text(jed(changed, h['package'].pins))
                        assert 'Not equivalent:' in run('jedcompare',
                            ['--sequential', 'test.jed', 'different.jed'], work, 1)
                        run('v8_power_seq_test', ['test.jed', library, p(2), p(4), p(6),
                            p(1) if registered else 0, out, low, 1], work)
                        # Wake-up uses the current clock level; sleeping
                        # pulses must not advance the saved clock history.
                        if registered:
                            wake = [f'000100{"LH"[low]}', f'111100{"LH"[low]}',
                                    f'110100{"LH"[1 - low]}', f'000100{"LH"[1 - low]}']
                            vectors(work, numbered, wake)
                            run('csim', ['-fl', 'test'], work)
                        # An omitted control defaults to the awake state.
                        vectors(work, numbered.replace(f'P{p(4)},', ''), awake)
                        run('csim', ['-fl', 'test'], work)
                        # The logical spelling of PD may itself be inverted.
                        inverted = [r[:2] + str(1 - int(r[2])) + r[3:] for r in rows]
                        vectors(work, numbered.replace(f'P{p(4)}', f'!P{p(4)}'), inverted)
                        run('csim', ['-fl', 'test'], work)
                        vectors(work, numbered, rows)
                        # Independent literal placement: true data and OE.
                        raw = [0] * 5893
                        def row(index, column):
                            raw[index * 44:(index + 1) * 44] = [1] * 44
                            raw[index * 44 + column] = 0
                        row(1, 20)
                        row(2, 4)
                        if registered:
                            row(0, 24)
                            row(131, 28)
                        raw[5808:5810] = [1 - low, int(not registered)]
                        raw[-1] = 1
                        (work / 'test.jed').write_text(jed(raw, h['package'].pins))
                        run('csim', ['-fl', 'test'], work)
                        # An active product may not read the reserved PD pair.
                        raw[2 * 44 + 12] = 0
                        (work / 'test.jed').write_text(jed(raw, h['package'].pins))
                        assert 'power-down pin is also used' in run('csim', ['-fl', 'test'], work, 1)
                        raw[2 * 44 + 13] = 0  # A contradictory product is disabled.
                        (work / 'test.jed').write_text(jed(raw, h['package'].pins))
                        vectors(work, numbered, [r[:-1] + '*' for r in rows])
                        run('csim', ['-fl', 'test'], work)

            work = root / f'{name}-disabled'
            work.mkdir()
            normal = 'g22v10lcc' if name.endswith('lcc') else 'g22v10'
            (work / 'test.pld').write_text(f'Name test; Device {normal}; pin {p(4)}=a; pin {p(23)}=q; q=a;')
            run('cupl', ['-jaxm1', 'test.pld'], work)
            bits = fuses(work / 'test.jed') + [0]
            (work / 'test.pld').unlink()
            (work / 'test.abs').unlink()
            (work / 'test.jed').write_text(jed(bits, h['package'].pins))
            vectors(work, f'P{p(4)},P{p(23)}', ['0L', '1H', '0L'])
            for options in ([], ['-u', catalog]):
                run('csim', ['-fl', *options, 'test'], work)
                assert 'Equivalent:' in run('jedcompare', [*options, 'test.jed', 'test.jed'], work)

            # Every plot label must follow its actual enable-row address.
            work = root / f'{name}-plot'
            work.mkdir()
            (work / 'test.pld').write_text(f'Name test; Device {name}; pin {p(2)}=a; pin {p(23)}=q; q=a;')
            run('cupl', ['-jafxm1', 'test.pld'], work)
            text = (work / 'test.doc').read_text()
            headers = re.findall(r'Pin #(\d+)\s+(\d+) Mode[^\n]*\n\s+(\d+)', text)
            starts = [1, 10, 21, 34, 49, 66, 83, 98, 111, 122]
            assert headers == [(str(p(23 - i)), f'{5808 + 2 * i:05d}', f'{row * 44:05d}')
                               for i, row in enumerate(starts)]
    print(f'PASS: 80 CP macrocell cases, two record audits, eight raw maps; {checks} native checks')


if __name__ == '__main__':
    main()
