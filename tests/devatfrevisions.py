#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Validate original and B-revision dual-register hardware descriptions."""
from collections import Counter
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, model, syntax
from devlang.compare import canonical, images, records, u16
from defects import fuses


def check_records(generated, reference):
    """Account for every changed record byte with narrow, reviewed rules."""
    for name, data in generated.items():
        is750 = name.startswith('v750')
        family = 'atf750c' if is750 else 'atf2500'
        a, _ = canonical(data, repairs=False, family=family)
        b, _ = canonical(reference[name], family=family)
        if is750:
            if name == 'v750lcc':
                assert (a[3][0][0], b[3][0][0]) == (3, 7)
                b[3][0][0] = 3
            if name == 'v750b':
                p = b[6][40]
                assert (u16(p, 2), p[6], p[7], p[8]) == (20, 27, 54, 54)
                p[8] = 55
            if name == 'v750blcc':
                aliases = [p for p in b[6] if u16(p, 2) in range(39, 49)]
                assert len(aliases) == 10 and all(p[8] == p[7] + 1 for p in aliases)
                arrays = [n for n in b[7] if n[4] == 14 and u16(n, 0) >= 72]
                assert len(arrays) == 30 and all(n[5] == 1 for n in arrays)
                for n in arrays:
                    n[5] = 0
            if 'b' in name:
                # canonical() reports this read-only feedback repair. Check
                # the original operands explicitly, including the type bit.
                old = [p for p in records(reference[name])[6] if p[4] == 36]
                new = [p for p in records(data)[6] if p[4] == 36]
                assert len(old) == len(new) == 10
                assert all(p[10:12] == b'\1\1' for p in old)
                assert all(p[10:] == bytes(6) for p in new)
        else:
            # Fuse addresses with zero selector width have no consumer.
            for rows in (a[6], b[6]):
                for p in rows:
                    if p[11] == 0:
                        p[10] = 0
                        p[12:16] = bytes(4)
            for rows in (a[7], b[7]):
                for n in rows:
                    if n[29] == 0:
                        n[18:22] = bytes(4)
            if name == 'v2500lcc':
                for offset, new, old in [(0, 7, 8), (11, 4, 2), (44, 96, 30)]:
                    assert (a[3][0][offset], b[3][0][offset]) == (new, old)
                    b[3][0][offset] = new
                buried = [n for n in b[7] if n[4] == 1 and u16(n, 2) > 44]
                assert len(buried) == 48 and all(n[5] == 4 for n in buried)
                for n in buried:
                    n[5] = 2
                assert a[3][0][41:43] == b'\x5d\0'
                assert [(u16(p, 2), p[5]) for p in a[6][-4:]] == [(4, 19), (26, 19), (11, 3), (33, 2)]
            if name == 'v2500blcc':
                assert (a[3][0][11], b[3][0][11]) == (4, 0)
                b[3][0][11] = 4
                assert Counter(bytes(p[2:]) for p in a[6][-4:]) == Counter(bytes(p[2:]) for p in b[6][-4:])
                b[6][-4:] = a[6][-4:]
            # Shared preset lookup uses array/pin/extension, not row order.
            assert Counter(map(bytes, a[7])) == Counter(map(bytes, b[7])), name
            assert [n for n in a[7] if n[4] != 3] == [n for n in b[7] if n[4] != 3], name
            b[7] = a[7]
        # Fuse-plot programs have behavioral coverage below. All other
        # records, including reserved bytes, must agree after these rules.
        a[8] = b[8] = []
        assert a == b, name


def check_invalid_sources():
    rejected = 0
    for family in ('atf750c', 'atf2500'):
        source = (ROOT / f'devices/families/{family}.dev').read_text()
        for before, after in [
                ('type { fixed = d }', 'type { fixed = t }'),
                ('type { fixed = d }', 'type { fixed = d select_fuse = 1 }'),
                ('source = clock_primary }', 'source = clock_secondary }'),
                ('global_clock = none', 'global_clock = pin(1)'),
                ('edge = rising source', 'edge = falling source')]:
            assert before in source
            try:
                devcompile.compile_text(source.replace(before, after, 1))
            except syntax.Error:
                rejected += 1
            else:
                raise AssertionError(after)
    source = (ROOT / 'devices/families/atf750c.dev').read_text()
    override = 'macrocell output23 { register_fuses = 14395 }'
    assert override in source
    # An inherited instance keeps its template and geometry while accepting
    # a revision-specific parameter. Repeating that template is also valid.
    assert devcompile.compile_text(source) == devcompile.compile_text(source.replace(
        override, 'macrocell output23 : dual_register { register_fuses = 14395 }'))
    for replacement in ['macrocell output23 : missing { register_fuses = 14395 }',
                        'macrocell output23 { register_fuses = 14395 unknown = 0 }',
                        'macrocell output23 { register_fuses = 14395 register ignored {} }']:
        try:
            devcompile.compile_text(source.replace(override, replacement))
        except syntax.Error:
            rejected += 1
        else:
            raise AssertionError(replacement)
    return rejected


def main():
    bindir = Path(sys.argv[1]).resolve()
    env = dict(os.environ, FUSECRAFT_SHARE=str(bindir.parent / 'share/fusecraft'))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    names = {'v750', 'v750lcc', 'v750b', 'v750blcc',
             'v2500', 'v2500lcc', 'v2500b', 'v2500blcc'}
    descriptions = [m for family in ('atf750c', 'atf2500')
                    for m in model.models(syntax.parse(
                        (ROOT / f'devices/families/{family}.dev').read_text()))
                    if m['mnemonic'] in names]
    data = binary.library(descriptions)
    generated = images(data)
    assert set(generated) == names
    rejected = check_invalid_sources()
    reference_data = devcompile.compile_directory(ROOT / 'devices', names, hardware=False)
    check_records(generated, images(reference_data))
    checks = feedback_checks = 0
    with tempfile.TemporaryDirectory(prefix='devatfrevisions-') as tmp:
        root = Path(tmp)
        library = root / 'hardware.dl'
        library.write_bytes(data)
        reference = root / 'catalog.dl'
        reference.write_bytes(reference_data)

        def run(tool, args, work, expected=0):
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               text=True, capture_output=True, timeout=30)
            assert p.returncode == expected, (work.name, tool, args, p.stdout + p.stderr)
            return p.stdout + p.stderr

        for m in descriptions:
            name, number = m['mnemonic'], m['package'].number
            assert set(m['fuse_owners']) == set(range(m['fuses']))
            loaded = root / f'{name}.image'
            run('devlib_read_test', [library, name, loaded], root)
            assert loaded.read_bytes() == generated[name], (name, 'reader repair required')
            is750 = m['architecture'] == 'atf750c'
            for cell in m['cells']:
                for role in ('combinational', 'd', 'controls', 'primary', 'secondary',
                             *(('t', 'global') if m['enhanced'] else ())):
                    for inverted in (False, True):
                        output = '!q' if inverted else 'q'
                        pins = [number(p) for p in ((1, 2, 3, 5, 6) if is750 else (1, 2, 17, 18, 19))]
                        source = f'Name test; Device {name}; '
                        source += ''.join(f'pin {p}={n}; ' for p, n in zip(pins, ('clk', 'a', 'r', 's', 'oe')))
                        output_pin = (15 if cell['pin'] == 14 else 14) if is750 and role == 'primary' else cell['pin']
                        source += f'pin {number(output_pin)}={output}; '
                        if role == 'combinational':
                            source += 'q=a;'
                            events = [('00001', 0), ('01001', 1), ('00001', 0)]
                        elif role in ('primary', 'secondary'):
                            alias = cell[role] if is750 else cell['feedback'][role].alias
                            source += f'pinnode {number(alias)}=b; b.d=a; b.ck=clk; q=b;'
                            events = [('C0001', 0), ('C1001', 1), ('00001', 1), ('C0001', 0)]
                        elif role == 't':
                            source += 'q.t=a; q.ck=clk;'
                            events = [('C1001', 1), ('C1001', 0), ('C0001', 0), ('C1001', 1)]
                        else:
                            source += 'q.d=a; '
                            source += ('q.ckmux=clk;' if is750 else "q.ce='b'1;") if role == 'global' else 'q.ck=clk;'
                            events = [('C0001', 0), ('C1001', 1), ('00001', 1), ('C0001', 0)]
                            if role == 'controls':
                                source += 'q.ar=r; q.sp=s; q.oe=oe;'
                                events += [('C1001', 1), ('00101', 0), ('00011', 0),
                                           ('C0011', 1), ('00000', 'Z'), ('00001', 1)]
                        vectors = [inputs + (level if isinstance(level, str) else 'LH'[level ^ inverted])
                                   for inputs, level in events]
                        maps = []
                        for label, lib in [('generated', library), ('catalog', reference)]:
                            work = root / f'{name}-{cell["pin"]}-{role}-{inverted}-{label}'
                            work.mkdir()
                            (work / 'test.pld').write_text(source)
                            run('cupl', ['-jaxm1', '-u', lib, 'test.pld'], work)
                            maps.append(fuses(work / 'test.jed'))
                            assert len(maps[-1]) == m['fuses']
                            if label == 'generated':
                                (work / 'test.si').write_text(f'ORDER:clk,a,r,s,oe,{output};\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                                for flags in ('-l', '-fl'):
                                    run('csim', [flags, '-u', lib, 'test'], work)
                        assert maps[0] == maps[1], (name, cell['pin'], role, inverted, 'fuse mismatch')
                        checks += 1

            work = root / f'{name}-plot'
            work.mkdir()
            (work / 'test.pld').write_text(f'Name test; Device {name}; pin {number(2)}=a; '
                                         f'pin {number(m["cells"][0]["pin"])}=q; q=a;')
            run('cupl', ['-jafxm1', '-u', library, 'test.pld'], work)
            rows = re.findall(r'(\d{5}) (?:Mode  )?([x-]+)', (work / 'test.doc').read_text())
            addresses = [f for first, bits in rows for f in range(int(first), int(first) + len(bits))]
            # The 750B plot retains the catalog's omission of its lone
            # compatibility bit; fuse ownership still includes that bit.
            expected = set(range(m['fuses'])) - ({14394} if name.startswith('v750b') else set())
            assert len(addresses) == len(set(addresses)) and set(addresses) == expected, (name, 'plot coverage')

            if not is750 or not m['enhanced']:
                continue
            for cell in m['cells']:
                for role in ('complement', 'tfb', 'alias'):
                    for inverted in (False, True):
                        # The dedicated feedback regression covers both
                        # physical-output polarities. Keep these cases for
                        # the catalog differences and raw register aliases.
                        if inverted and role != 'alias':
                            continue
                        work = root / f'{name}-{cell["pin"]}-{role}-{inverted}-feedback'
                        work.mkdir()
                        output = '!q' if inverted else 'q'
                        observer = 14 if cell['pin'] != 14 else 15
                        kind = 't' if role == 'complement' else 'd'
                        source = (f'Name test; Device {name}; pin {number(1)}=clk; pin {number(2)}=a; '
                                  f'pin {number(cell["pin"])}={output}; pin {number(observer)}=y; '
                                  f'q.{kind}=a; q.ck=clk; ')
                        source += ('y=!q;' if role == 'complement' else 'y=q.tfb;' if role == 'tfb' else
                                   f'pinnode {number(cell["primary"])}=b; y=b;')
                        (work / 'test.pld').write_text(source)
                        run('cupl', ['-jaxm1', '-u', library, 'test.pld'], work)
                        states = [0, 1, 0, 0, 1] if kind == 't' else [0, 1, 1, 0, 1]
                        vectors = []
                        for inputs, q in zip(('C0', 'C1', 'C1', 'C0', 'C1'), states):
                            y = 1 - q if role == 'complement' else q
                            vectors.append(inputs + 'LH'[q ^ inverted] + 'LH'[y])
                        si = f'ORDER:clk,a,{output},y;\nVECTORS:\n' + '\n'.join(vectors) + '\n'
                        (work / 'test.si').write_text(si)
                        for flags in (('-fl',) if role == 'tfb' else ('-l', '-fl')):
                            run('csim', [flags, '-u', library, 'test'], work)
                        if role == 'complement' and cell == m['cells'][0]:
                            (work / 'test.si').write_text(si.replace(vectors[0], vectors[0][:-1] + 'L', 1))
                            for flags in ('-l', '-fl'):
                                log = run('csim', [flags, '-u', library, 'test'], work, expected=1)
                                assert 'for y' in log
                        feedback_checks += 1
    print(f'PASS: {checks} macrocell cases, {feedback_checks} feedback cases, '
          f'8 record audits and plots, {rejected} rejected descriptions')


if __name__ == '__main__':
    main()
