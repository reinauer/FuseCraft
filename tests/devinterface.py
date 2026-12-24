#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Exercise named interface graphs, template expansion and registration."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import catalog
from devlang.syntax import Error

SOURCE = '''format = 1
family FIXED {
    representation = interface
    package { pins = 20 }
    power { ground = 10 supply = 20 }
    fuses { count = 320 }
    compiler { product_rows = 16 initial_term_capacity = 16 array_slots = auto input_line_slots = auto download = jedec }
    resources {
        signals = [reserved, input_b, input_a, ground, supply]
        products = [reserved, sum_first, sum_second]
        groups = [reserved, enable_first]
    }
    template sum {
        parameters = [pin, products, address]
        product logic { resource = products pin = pin polarity = negative first_fuse = address columns = 20 count = 2 }
        output pad { products = products pin = pin polarity = negative active = yes }
    }
    input a { signal = input_a pin = 1 high = 2 low = 3 }
    input b { signal = input_b pin = 2 high = 0 low = 1 }
    input ground { signal = ground pin = 10 role = ground }
    input supply { signal = supply pin = 20 role = supply }
    instance first : sum { pin = 19 products = sum_first address = 0 }
    instance second : sum { pin = 18 products = sum_second address = 2 * 20 }
    connection enable { source = signal(input_b) pin = 2 group = enable_first source_pin = 1 }
}
device example : FIXED {}
device alternate : FIXED {
    instance second : sum { pin = 17 products = sum_second address = 4 * 20 }
}
'''


def rejected(source):
    try:
        devcompile.compile_text(source)
    except Error:
        return
    raise AssertionError('invalid interface was accepted')


def main():
    data = devcompile.compile_text(SOURCE)
    entries = catalog.entries(data)
    assert [e['name'] for e in entries] == ['example', 'alternate']
    a, b = [catalog.records(e['image']) for e in entries]
    assert struct.unpack_from('<HH', a[3][0], 39) == (3, 5)
    assert [(struct.unpack_from('<HH', r), r[7], r[8]) for r in a[6]] == [
        ((2, 1), 2, 3), ((1, 2), 0, 1), ((3, 10), 0, 0), ((4, 20), 0, 0)]
    assert [struct.unpack_from('<HHBB', r) for r in a[7]] == [
        (1, 19, 14, 1), (1, 19, 0, 1), (2, 18, 14, 1), (2, 18, 0, 1)]
    assert struct.unpack_from('<I', a[7][2], 10)[0] == 40
    assert struct.unpack_from('<I', b[7][2], 10)[0] == 80
    assert struct.unpack_from('<H', b[7][2], 2)[0] == 17
    assert struct.unpack_from('<H', a[10][0])[0] == 1
    assert struct.unpack_from('<H', a[10][0], 7)[0] == 1
    assert catalog.entries(devcompile.compile_text(SOURCE, devices=['alternate']))[0]['image'] == entries[1]['image']
    for old, new in [('input_a, ground', 'input_b, ground'),
                     ('signal = input_a', 'signal = missing'),
                     ('signal = input_a', 'signal = 2'),
                     ('products = sum_second', 'products = absent'),
                     ('group = enable_first', 'group = missing'),
                     ('source = signal(input_b)', 'source = signal(sum_first)'),
                     ('high = 2', 'high = 256'),
                     ('columns = 20', 'typo = 20'),
                     ('first : sum', 'first : missing'),
                     ('address = 0', 'addr = 0'),
                     ('parameters = [pin, products, address]', 'parameters = [pin, pin, address]'),
                     ('representation = interface', 'representation = unsupported')]:
        assert old in SOURCE
        rejected(SOURCE.replace(old, new))
    grouped = SOURCE.split('device alternate')[0].replace(
        'instance first : sum { pin = 19 products = sum_first address = 0 }\n'
        '    instance second : sum { pin = 18 products = sum_second address = 2 * 20 }',
        'instances outputs : sum { pin = [19, 18] products = [sum_first, sum_second] address = [0, 2 * 20] }')
    assert catalog.entries(devcompile.compile_text(grouped))[0]['image'] == entries[0]['image']
    for old, new in [('pin = [19, 18]', 'pin = [19]'),
                     ('pin = [19, 18]', 'pin = 19'),
                     ('address = [0, 2 * 20]', 'address = [0, 65536 * 65536]')]:
        rejected(grouped.replace(old, new))
    rejected(grouped.replace('pin = [19, 18]', 'pin = []').replace(
        'products = [sum_first, sum_second]', 'products = []').replace('address = [0, 2 * 20]', 'address = []'))
    rejected(SOURCE + '\nfamily A : B {} family B : A {}')
    with tempfile.TemporaryDirectory(prefix='devinterface-') as temp:
        root = Path(temp)
        archive = root / 'archive'
        archive.mkdir()
        original = ROOT / 'devices/cupl/p10l8.dev'
        (archive / original.name).write_bytes(original.read_bytes())
        (archive / 'manifest.json').write_text(json.dumps(dict(format='fusecraft-device-catalog-1', entries=[
            dict(name='p10l8', file=original.name, flags=3)])))
        family = root / 'base.dev'
        family.write_bytes((ROOT / 'devices/families/pal_simple.dev').read_bytes())
        # Keep one explicitly selected hardware entry. Interfaces must not
        # shadow hardware; registrations are checked before selection.
        source = (ROOT / 'devices/cupl/p12l6.dev').read_text()
        (archive / 'p12l6.dev').write_text(source)
        manifest = json.loads((archive / 'manifest.json').read_text())
        manifest['entries'].append(dict(name='p12l6', file='p12l6.dev', flags=1))
        (archive / 'manifest.json').write_text(json.dumps(manifest))
        interfaces = root / 'interfaces'
        interfaces.mkdir()
        text = SOURCE.replace('device example', 'device p12l6').split('device alternate')[0]
        (interfaces / 'example.dev').write_text(text)
        definition = dict(file='example.dev', devices=['p12l6'])
        registration = interfaces / 'example.json'
        registration.write_text(json.dumps(definition))
        (root / 'manifest.json').write_text(json.dumps(dict(format='fusecraft-device-catalog-set-3',
            catalogs=['archive'], hardware=[dict(file='base.dev', devices=['p10l8'])], interfaces='interfaces')))
        combined = catalog.entries(devcompile.compile_directory(root))
        assert [e['name'] for e in combined] == ['p10l8', 'p12l6']
        assert combined[0]['flags'] == 3
        assert combined[1]['image'] == entries[0]['image']
        archival = devcompile.compile_directory(root, hardware=False)
        assert catalog.entries(archival)[1]['image'] != combined[1]['image']
        selected = devcompile.compile_directory(root, ['p12l6'])
        assert catalog.entries(selected)[0]['image'] == combined[1]['image']
        cli = subprocess.run([sys.executable, str(ROOT / 'tools/devcompile.py'), str(interfaces / 'example.dev'),
                              '-o', str(root / 'example.dl')], capture_output=True, text=True)
        assert cli.returncode == 0, cli.stderr
        assert catalog.entries((root / 'example.dl').read_bytes())[0]['image'] == entries[0]['image']
        for bad in [dict(file='../base.dev', devices=['p12l6']), dict(file='example.dev', devices=[]),
                    dict(file='example.dev', devices=['p10l8']), dict(file='example.dev', devices=['absent']),
                    dict(file='example.dev', devices=['p12l6', 'p12l6']),
                    dict(file='example.dev', devices=['p12l6', 'p14l4'])]:
            registration.write_text(json.dumps(bad))
            try:
                devcompile.compile_directory(root)
            except Error:
                pass
            else:
                raise AssertionError(f'accepted invalid registration {bad}')
        registration.write_text(json.dumps(definition))
        (interfaces / 'duplicate.json').write_text(json.dumps(definition))
        try:
            devcompile.compile_directory(root)
        except Error:
            pass
        else:
            raise AssertionError('accepted duplicate registration')
    print('PASS: named interface resources, templates, inheritance, CLI and registered source selection')


if __name__ == '__main__':
    main()
