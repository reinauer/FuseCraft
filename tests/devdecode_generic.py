#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Model-driven capabilities and DL-driven custom logic remain compatible."""
import ast
import copy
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
from devlang import binary, catalog, decoder
from defects import fuses


def descriptors(text):
    text = re.sub(r'(\d+)u\b', r'\1', text)
    found = {}
    for name, body in re.findall(r'\{"([a-z0-9_]+)", ([0-9, {}]+)\},', text):
        found[name] = ast.literal_eval('[' + body.replace('{', '[').replace('}', ']') + ']')
    return found


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    models = []
    generated = devcompile.compile_directory(ROOT / 'devices', decoder_models=models)
    assert generated == library.read_bytes()
    entries = {e['name']: e for e in catalog.entries(generated)}
    tables = descriptors(decoder.generate(models).decode())
    assert len(tables) == 158 and tables['p16n8'][3] == 0
    assert {'p12h10', 'p14h8', 'p16h6', 'p18h4', 'p20h10', 'p20h2', 'p20h8', 'p20p10'} <= tables.keys()
    for name, fields in tables.items():
        header = catalog.records(entries[name]['image'])[3][0]
        assert fields[0] == struct.unpack_from('<I', header, 21)[0]
        assert fields[2] == header[8]
        if fields[1] and header[61]:
            assert fields[1] == struct.unpack_from('<I', header, 62)[0]
            assert fields[1] + header[61] == fields[0]
    assert tables['g22v10cp'] == [5893, 0, 24, 0, 0, 0, [[5892, 1, 1], 4, 12, 13]]
    assert tables['g22v10cplcc'] == [5893, 0, 28, 0, 0, 0, [[5892, 1, 1], 5, 12, 13]]
    assert tables['p19r8r'][4] == 14 and tables['p19r8rlcc'][4] == 17
    assert tables['p22rx8'][:6] == [3616, 0, 24, 128, 0, 0]
    assert tables['p22rx8lcc'][:6] == [3616, 0, 28, 128, 0, 0]
    for name, count, pins, enable in (('f103', 297, 28, 19),
                                      ('f162', 165, 24, 15), ('f163', 225, 24, 17)):
        assert tables[name][:6] == [count, 0, pins, 4, 0, enable]
    assert tables['p18v8'][1] == 0  # Opaque storage is not an optional signature.
    source = (ROOT / 'devices/families/gal22v10.dev').read_text()
    # The package map determines the CP endpoint in both generated outputs.
    remapped = source.replace('physical = [2..7, 9..14, 16..21, 23..28]',
                              'physical = [2, 3, 5, 4, 6, 7, 9..14, 16..21, 23..28]')
    changed_models = []
    changed = devcompile.compile_text(remapped, decoder_models=changed_models)
    remapped_table = descriptors(decoder.generate(changed_models).decode())
    assert remapped_table['g22v10cplcc'][-1] == [[5892, 1, 1], 4, 12, 13]
    image = next(e['image'] for e in catalog.entries(changed) if e['name'] == 'g22v10cplcc')
    assert any(p[4:6] == bytes([40, 25]) and struct.unpack_from('<H', p, 2)[0] == 4
               for p in catalog.records(image)[6])
    checks = 0
    with tempfile.TemporaryDirectory(prefix='generic-model-') as temp:
        root = Path(temp)

        def run(tool, args, work=root, code=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            result = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                                    capture_output=True, text=True, timeout=40)
            checks += 1
            assert result.returncode == code, (args, result.returncode, result.stdout, result.stderr)
            return result.stdout + result.stderr

        # Keep the previously accepted catalog aliases when replacing name
        # and fuse-count dispatch. This checks admission, not silicon proof.
        for name in ('p1020ev8', 'p1020ev8lcc', 'p7b336', 'p22v10tlcc', 'p16n8'):
            h = catalog.records(entries[name]['image'])[3][0]
            count = struct.unpack_from('<I', h, 21)[0]
            jed = root / 'compat.jed'
            jed.write_text(f'\x02Device {name}*QF{count}*QP{h[8]}*F1*\x030000\n')
            run('jedcompare', ['--list-state', '-u', library, '-d', name, jed])
        # Ordinary logic remains supplied by DL. Changing an input pair is
        # valid here because it does not change generated control metadata.
        entry = entries['g22v10']
        parts = catalog.records(entry['image'])
        for pin in parts[6]:
            if struct.unpack_from('<H', pin, 2)[0] == 2:
                pin[7], pin[8] = pin[8], pin[7]
        custom = root / 'custom.dl'
        custom.write_bytes(catalog.pack_library([dict(entry, image=binary.image(parts))]))
        maps = []
        for label, lib in (('normal', library), ('changed', custom)):
            work = root / label
            work.mkdir()
            (work / 'test.pld').write_text('Name test;Device g22v10;Pin 2=a;Pin 23=q;q=a;')
            run('cupl', ['-jm0', '-u', lib, 'test.pld'], work)
            maps.append(fuses(work / 'test.jed'))
            (work / 'test.si').write_text('ORDER:P2,P23;\nVECTORS:\n0L\n1H\n')
            run('csim', ['-fl', '-u', lib, 'test'], work)
            assert 'Equivalent:' in run('jedcompare', ['--sequential', '-u', lib,
                                                       'test.jed', 'test.jed'], work)
        assert sum(a != b for a, b in zip(*maps)) == 2
        # A compatibility CP input may be repaired only with its actual pair.
        for name, output, inp, pd in (('g22v10cp', 23, 2, 4), ('g22v10cplcc', 27, 3, 5)):
            work = root / name
            work.mkdir()
            (work / 'test.pld').write_text(f'Name test;Device {name};Pin {inp}=a;Pin {output}=q;q=a;')
            run('cupl', ['-jm0', '-u', library, 'test.pld'], work)
            (work / 'test.si').write_text(f'ORDER:P{inp},P{pd},P{output};\nVECTORS:\n00L\n10H\n')
            entry = entries[name]
            for bad in (False, True):
                parts = copy.deepcopy(catalog.records(entry['image']))
                pin = next(p for p in parts[6] if struct.unpack_from('<H', p, 2)[0] == pd)
                pin[4:9] = bytes([0, 0, 0, 13 if bad else 12, 12 if bad else 13])
                custom.write_bytes(catalog.pack_library([dict(entry, image=binary.image(parts))]))
                result = run('csim', ['-fl', '-u', custom, name, 'test'], work, int(bad))
                if bad:
                    assert 'generated power-down columns differ from library' in result
    print(f'PASS: 149 model capabilities, CP package mutation and {checks} runtime checks')


if __name__ == '__main__':
    main()
