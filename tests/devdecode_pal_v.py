#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check fixed V-interface mode controls against independent fuse positions."""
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
from devlang import binary, catalog
from devdecode_pal_controls import u16, u32
from csim_jed import vector_lines
from devpal_simple import GEOMETRY

NAMES = {f'p{size}p{len(cells)}v': size for size, (_, cells) in GEOMETRY.items()}


def tables(text):
    def literal(value):
        value = re.sub(r'UINT64_C\((\d+)\)', r'\1', value)
        return ast.literal_eval(value.replace('{', '[').replace('}', ']'))
    groups = {name: literal('{' + body + '}') for name, body in re.findall(
        r'static const devdecode_pal_v_mode_t (pal_v_mode_\d+)\[\] = \{\n(.*?)\n\};', text, re.S)}
    result = {}
    for row in re.findall(r'^    (\{"p(?:10|12|14|16)p\d+v"[^\n]+),$', text, re.M):
        name, fuses, binding, pins, count, group = literal(re.sub(r'\b(pal_v_mode_\d+)\b', r'"\1"', row))
        assert len(groups[group]) == count
        result[name] = dict(fuses=fuses, binding=binding, pins=pins, mode=groups[group])
    return result


def main():
    bindir = Path(sys.argv[1]).resolve()
    default = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(default.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='devdecode-pal-v-') as temp:
        root = Path(temp)

        def run(command, directory, wanted=0):
            nonlocal checks
            p = subprocess.run(list(map(str, command)), cwd=directory, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == wanted, (command, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def native(tool, args, directory, wanted=0):
            return run([bindir / (tool + ('.exe' if os.name == 'nt' else '')), *args], directory, wanted)

        for name, size in sorted(NAMES.items()):
            target = root / name
            target.mkdir()
            source = ROOT / 'devices/families' / f'native_pal_p{size}.dev'
            text = source.read_text()
            inputs, cells = GEOMETRY[size]
            plane = 32 * size * 2

            def generate(source, prefix, wanted=0):
                dl, c = target / (prefix + '.dl'), target / (prefix + '.c')
                run([sys.executable, ROOT / 'tools/devcompile.py', source, '-o', dl,
                     '--decoder-output', c, '--device', name], target, wanted)
                return dl, c

            dl, c = generate(source, 'canonical')
            models = tables(c.read_text())
            assert models.keys() == {name}
            model = models[name]
            expected_modes = [[plane + 3*i + bit, plane + 3*i + bit, 1-bit]
                              for i in range(len(cells)) for bit in range(2)]
            assert model['fuses'] == plane + 3*len(cells) and model['pins'] == 20
            assert model['mode'] == expected_modes
            entry, = catalog.entries(dl.read_bytes())
            assert entry['name'] == name
            archive = target / 'archive.dl'
            archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', [name], hardware=False))
            assert catalog.entries(archive.read_bytes())[0]['image'] == entry['image']
            all_dl, all_c = generate(ROOT / 'devices', 'directory')
            assert tables(all_c.read_text()) == models
            assert catalog.entries(all_dl.read_bytes())[0]['image'] == entry['image']
            # A legal mode-encoding edit must change both the compiler's
            # initializer and the generated runtime condition.
            changed = target / 'changed.dev'
            old = f'first_fuse = {plane} last_fuse = {plane} value = 1'
            assert old in text
            changed.write_text(text.replace(old, f'first_fuse = {plane} last_fuse = {plane} value = 0'))
            changed_dl, changed_c = generate(changed, 'changed')
            expected = copy.deepcopy(model)
            expected['mode'][:2] = [[plane, plane+1, 0]]
            assert tables(changed_c.read_text()) == {name: expected}
            assert catalog.entries(changed_dl.read_bytes())[0]['image'] != entry['image']
            invalid = target / 'invalid.dev'
            invalid.write_text(text.replace(f'rows = 32 columns = {size*2}',
                                            f'rows = 31 columns = {size*2}', 1))
            before = dl.read_bytes(), c.read_bytes()
            generate(invalid, 'canonical', 1)
            assert (dl.read_bytes(), c.read_bytes()) == before
            missing_dl, missing_c = generate(invalid, 'missing', 1)
            assert not missing_dl.exists() and not missing_c.exists()
            pin, out = inputs[0], cells[0][0]
            (target / 'test.pld').write_text(f'Name test;Device {name};Pin {pin}=a;Pin {out}=q;q=a;')
            native('cupl', ['-jam0', '-u', dl, 'test.pld'], target)
            (target / 'test.si').write_text(f'ORDER:P{pin},P{out};\nVECTORS:\n0L\n1H\n0L\n')
            (target / 'test.pld').unlink()
            (target / 'test.abs').unlink()

            def admitted(lib):
                native('csim', ['-fl', '-u', lib, name, 'test'], target)
                rows = [line[6:].replace(' ', '') for line in vector_lines((target / 'test.so').read_text())]
                assert rows == ['0L', '1H', '0L']
                assert 'Equivalent:' in native('jedcompare', ['--sequential', '-u', lib,
                       '-d', name, 'test.jed', 'test.jed'], target)

            for lib in (dl, default, archive):
                admitted(lib)
            parts = catalog.records(entry['image'])
            meta = copy.deepcopy(parts)
            meta[3][0][0] ^= 1
            for n in meta[7]:
                n[26] ^= 0x5a
            metadata = target / 'metadata.dl'
            metadata.write_bytes(catalog.pack_library([dict(entry, image=binary.image(meta))]))
            admitted(metadata)
            for kind in ('column', 'selector', 'product'):
                changed = copy.deepcopy(parts)
                if kind == 'column':
                    p = next(p for p in changed[6] if u16(p, 2) == pin)
                    p[7], p[8] = p[8], p[7]
                elif kind == 'selector':
                    n = next(n for n in changed[7] if n[4] == 0)
                    n[7] ^= 1
                else:
                    n = next(n for n in changed[7] if n[4] == 14)
                    struct.pack_into('<I', n, 10, u32(n, 10) + size*2)
                bad = target / (kind + '.dl')
                bad.write_bytes(catalog.pack_library([dict(entry, image=binary.image(changed))]))
                for tool, args, code in [('csim', ['-fl', '-u', bad, name, 'test'], 1),
                        ('jedcompare', ['--sequential', '-u', bad, '-d', name, 'test.jed', 'test.jed'], 2)]:
                    assert 'generated PAL V model' in native(tool, args, target, code)
    print(f'PASS: four PAL V mode tables, source mutations and {checks} checks')


if __name__ == '__main__':
    main()
