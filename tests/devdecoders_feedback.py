#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Paired feedback tables, package remapping and library admission."""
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


def tables(text):
    cells = {}
    for index, body in re.findall(
            r'static const devdecode_feedback_cell_t feedback_cells_(\d+)\[\] = \{\n(.*?)\n\};',
            text, re.S):
        cells[int(index)] = ast.literal_eval('[' + body.replace('{', '[').replace('}', ']') + ']')
    devices = {}
    for name, fuses, binding, pins, count, index in re.findall(
            r'\{"([a-z0-9_]+)", (\d+), UINT64_C\((\d+)\), (\d+), (\d+), feedback_cells_(\d+)\}', text):
        assert name not in devices
        devices[name] = dict(fuses=int(fuses), binding=int(binding), pins=int(pins),
                             cells=cells[int(index)])
        assert len(devices[name]['cells']) == int(count)
    return devices


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='feedback-model-') as temp:
        root = Path(temp)

        def run(tool, args, work=root, code=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            result = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                                    capture_output=True, text=True, timeout=40)
            checks += 1
            assert result.returncode == code, (args, result.returncode, result.stdout, result.stderr)
            return result.stdout + result.stderr

        for filename in ('peel.dev', 'pal22vp10.dev'):
            source = (ROOT / 'devices/families' / filename).read_text()
            models = []
            data = devcompile.compile_text(source, decoder_models=models)
            entries = {entry['name']: entry for entry in catalog.entries(data)}
            descriptions = tables(decoder.generate(models).decode())
            assert descriptions.keys() == entries.keys()
            # Both compiler entry paths must collect the same selected models.
            selected = []
            devcompile.compile_directory(ROOT / 'devices', sorted(entries), decoder_models=selected)
            assert tables(decoder.generate(selected).decode()) == descriptions
            for name, d in descriptions.items():
                # Physical encodings are an independent oracle. Reserved
                # two-bit feedback code 2 is never treated as a live source.
                for mode in range(4):
                    expected = ([2, 1, 255, 0] if name == 'p18cv8' else
                                [2, 0, 255, 255] if name.startswith('p22vp10') and mode < 2 else
                                [0, 0, 255, 255] if name.startswith('p22vp10') else
                                ([2, 0] if mode < 2 else [0, 2]) +
                                ([255, 255] if name == 'p22cv10lcc' else [255, 1]))
                    assert all(cell[5][mode] == expected for cell in d['cells']), (name, mode)
                for i, cell in enumerate(d['cells']):
                    config = 2664 if name == 'p18cv8' else 4048 if name.startswith('p20cg10') else 5808
                    stride = 2 if name == 'p22cv10lcc' or name.startswith('p22vp10') else 4
                    assert cell[1:3] == [d['pins'] + i + 1, config + stride * i]
                    assert cell[3:5] == ([5828 + i, 1] if stride == 2 else [config + stride*i + 2, 2])
            if filename == 'peel.dev':
                # A valid package swap must move physical decoder endpoints
                # and corresponding DL pins, not merely change the binding.
                changed = source.replace('17, 18, 19, 20] unconnected = []',
                                         '17, 19, 18, 20] unconnected = []', 1)
                assert changed != source
                modified_models = []
                modified = devcompile.compile_text(changed, decoder_models=modified_models)
                changed_tables = tables(decoder.generate(modified_models).decode())
                original = descriptions['p18cv8']
                actual = changed_tables['p18cv8']
                assert actual['binding'] != original['binding'] and modified != data
                expected = copy.deepcopy(original['cells'])
                expected[0][0], expected[1][0] = expected[1][0], expected[0][0]
                assert actual['cells'] == expected
                changed_image = next(e['image'] for e in catalog.entries(modified) if e['name'] == 'p18cv8')
                pin_rows = catalog.records(changed_image)[6]
                assert any(struct.unpack_from('<H', p, 2)[0] == 18 and p[7:9] == bytes([6, 7])
                           for p in pin_rows)

            archive = root / (filename + '.archive.dl')
            archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', sorted(entries), hardware=False))
            for name, entry in entries.items():
                work = root / name
                work.mkdir()
                d = descriptions[name]
                output = d['cells'][0][0]
                input_pin = 3 if d['pins'] == 28 else 2
                (work / 'test.pld').write_text(
                    f'Name test;Device {name};Pin {input_pin}=a;Pin {output}=q;q=a;')
                run('cupl', ['-jam0', '-u', library, 'test.pld'], work)
                (work / 'test.si').write_text(f'ORDER:P{input_pin},P{output};\nVECTORS:\n0L\n1H\n')
                error = 'device library does not match generated feedback model'
                for lib in (library, archive):
                    if (name, lib) == ('p20cg10lcc', archive):
                        # Its archival image keeps the 24-pin DIP numbering,
                        # which is not the PLCC28 model of this name.
                        assert error in run('csim', ['-fl', '-u', lib, name, 'test'], work, 1)
                        assert 'has QP28, device p20cg10lcc has 24 pins' in run(
                            'jedcompare', ['--sequential', '-u', lib, '-d', name,
                                           'test.jed', 'test.jed'], work, 2)
                        continue
                    run('csim', ['-fl', '-u', lib, name, 'test'], work)
                    assert 'Equivalent:' in run('jedcompare', ['--sequential', '-u', lib, '-d', name,
                                                               'test.jed', 'test.jed'], work)
                parts = catalog.records(entry['image'])
                metadata = copy.deepcopy(parts)
                metadata[3][0][0] ^= 1
                for node in metadata[7]:
                    node[26] ^= 0x5a
                custom = work / 'custom.dl'
                custom.write_bytes(catalog.pack_library([dict(entry, image=binary.image(metadata))]))
                run('csim', ['-fl', '-u', custom, name, 'test'], work)
                changed = copy.deepcopy(parts)
                pin = next(p for p in changed[6] if struct.unpack_from('<H', p, 2)[0] == input_pin
                           and p[7] != p[8])
                pin[7], pin[8] = pin[8], pin[7]
                custom.write_bytes(catalog.pack_library([dict(entry, image=binary.image(changed))]))
                assert error in run('csim', ['-fl', '-u', custom, name, 'test'], work, 1)
                assert error in run('jedcompare', ['--sequential', '-u', custom, '-d', name,
                                                   'test.jed', 'test.jed'], work, 2)
        # Alternate two packages of different architectures in the same
        # equivalence process; saved simulator state must own its behavior.
        for left, right in (('p20cg10', 'p22vp10'), ('p22vp10', 'p20cg10')):
            assert 'Equivalent:' in run('jedcompare', ['--sequential', '-u', library,
                                                       root / left / 'test.jed', root / right / 'test.jed'])
    print(f'PASS: seven feedback models, encoding matrices, package mutation and {checks} runtime checks')


if __name__ == '__main__':
    main()
