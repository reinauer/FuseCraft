#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Reject incomplete family catalogs, including when selecting one device."""
import copy
import json
from pathlib import Path
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import catalog
from devlang.syntax import Error


def main():
    names = ['p10l8', 'mach110', 'p12l6']
    originals = {}
    for directory in ('Atmel', 'cupl'):
        folder = ROOT / 'devices' / directory
        manifest = json.loads((folder / 'manifest.json').read_text())
        for entry in manifest['entries']:
            if entry['name'] in names and entry['name'] not in originals:
                originals[entry['name']] = entry, folder / entry['file']
    with tempfile.TemporaryDirectory(prefix='devcatalog-complete-') as temporary:
        root = Path(temporary)
        archive = root / 'source'
        archive.mkdir()
        entries = []
        for name in names:
            entry, source = originals[name]
            filename = name + '.dev'
            (archive / filename).write_text(source.read_text())
            entries.append(dict(name=name, file=filename, flags=entry['flags']))
        archive_manifest = dict(format='fusecraft-device-catalog-1', entries=entries)
        (archive / 'manifest.json').write_text(json.dumps(archive_manifest))
        (root / 'hardware.dev').write_text((ROOT / 'devices/families/pal_simple.dev').read_text())
        (root / 'fitter.dev').write_text((ROOT / 'devices/fitters/mach110.dev').read_text())
        manifest = dict(format='fusecraft-device-catalog-set-4', catalogs=['source'],
                        hardware=[dict(file='hardware.dev', devices=['p10l8', 'p12l6'])],
                        fitters=[dict(file='fitter.dev', devices=['mach110'])])

        def compile_with(definition, selected=None, **kwargs):
            (root / 'manifest.json').write_text(json.dumps(definition))
            return devcompile.compile_directory(root, selected, **kwargs)

        previous = compile_with(manifest)
        manifest['format'] = 'fusecraft-device-catalog-set-5'
        assert compile_with(manifest) == previous
        expected = catalog.entries(previous)
        assert [e['name'] for e in expected] == names
        def images(rows):
            return [(e['name'], e['flags'], e['image']) for e in rows]

        for selected in ([name] for name in names):
            actual = catalog.entries(compile_with(manifest, selected))
            assert images(actual) == images(e for e in expected if e['name'] in selected)

        rejected = 0

        def reject(definition, text, selected=None):
            nonlocal rejected
            try:
                compile_with(definition, selected)
            except Error as exc:
                assert text in str(exc), (text, str(exc))
                rejected += 1
            else:
                raise AssertionError(('accepted incomplete catalog', definition, selected))

        # An unrelated --device selection cannot hide a missing provider.
        for category in ('hardware', 'fitters'):
            broken = copy.deepcopy(manifest)
            broken[category] = []
            reject(broken, 'no generated provider')
            reject(broken, 'no generated provider', ['p10l8'])
            assert compile_with(broken, hardware=False) == devcompile.compile_directory(archive)
        broken = copy.deepcopy(manifest)
        broken['hardware'][0]['devices'].remove('p12l6')
        reject(broken, 'no generated provider', ['p10l8'])

        for category in ('hardware', 'fitters'):
            broken = copy.deepcopy(manifest)
            broken[category].append(copy.deepcopy(broken[category][0]))
            reject(broken, 'duplicate complete catalog provider', ['p10l8'])
        broken = copy.deepcopy(manifest)
        broken['fitters'][0]['devices'].append('p10l8')
        reject(broken, 'duplicate complete catalog provider')
        broken = copy.deepcopy(manifest)
        broken['hardware'][0]['devices'].append('missing')
        reject(broken, 'no archival entry', ['p10l8'])
        broken = copy.deepcopy(manifest)
        broken['hardware'][0]['devices'].append('p10l8')
        reject(broken, 'duplicate complete catalog provider')

        # Verify all source paths even when the selected device uses another.
        for filename in ('missing.dev', '../outside.dev', str(root / 'fitter.dev'), 'fitter.txt'):
            broken = copy.deepcopy(manifest)
            broken['fitters'][0]['file'] = filename
            reject(broken, 'provider must be a .dev file', ['p10l8'])
        for category in ('hardware', 'fitters'):
            broken = copy.deepcopy(manifest)
            broken[category] = 'invalid'
            reject(broken, 'must be a list')
            broken = copy.deepcopy(manifest)
            broken[category][0]['devices'] = []
            reject(broken, 'requires file and nonempty devices')
        broken = copy.deepcopy(manifest)
        broken['interfaces'] = 'interfaces'
        reject(broken, 'fields do not match')

        # A provider must emit the requested device with the proper category.
        (root / 'wrong-hardware.dev').write_text((root / 'hardware.dev').read_text().replace(
            'mnemonic = p10l8', 'mnemonic = mach110'))
        broken = copy.deepcopy(manifest)
        broken['fitters'] = []
        broken['hardware'].append(dict(file='wrong-hardware.dev', devices=['mach110']))
        reject(broken, 'cannot replace an external-fitter device')
        (root / 'wrong-fitter.dev').write_text((root / 'fitter.dev').read_text().replace(
            'device mach110 :', 'device p10l8 :'))
        broken = copy.deepcopy(manifest)
        broken['hardware'][0]['devices'].remove('p10l8')
        broken['fitters'].append(dict(file='wrong-fitter.dev', devices=['p10l8']))
        reject(broken, 'cannot replace a native device')
        broken = copy.deepcopy(manifest)
        broken['hardware'][0]['file'] = 'fitter.dev'
        reject(broken, 'must use a hardware description')

        # Complete catalogs can have only native or only fitter entries.
        for category, selected in (('hardware', ['p10l8', 'p12l6']), ('fitters', ['mach110'])):
            single = copy.deepcopy(manifest)
            single['fitters' if category == 'hardware' else 'hardware'] = []
            subset = dict(archive_manifest, entries=[e for e in entries if e['name'] in selected])
            (archive / 'manifest.json').write_text(json.dumps(subset))
            result = catalog.entries(compile_with(single))
            assert images(result) == images(e for e in expected if e['name'] in selected)
    print(f'PASS: complete native/fitter catalogs, subset selection and {rejected} rejected defects')


if __name__ == '__main__':
    main()
