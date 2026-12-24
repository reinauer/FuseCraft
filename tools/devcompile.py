#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compile readable .dev descriptions into a standalone .dl library."""
import argparse
from contextlib import ExitStack
import json
from pathlib import Path
import sys

from devlang.syntax import Error, parse, symbol
from devlang.model import models
from devlang.binary import library
from devlang.compare import compare_libraries
from devlang import catalog, interface, fitter


def compile_text(text, filename='<input>', devices=None, *, decoder_models=None):
    tree = parse(text, filename)
    if any(d.fields.get('architecture') == symbol('external_fitter') for d in tree.children):
        entries = fitter.compile_tree(tree)
        if devices:
            missing = set(devices) - {e['name'] for e in entries}
            if missing:
                raise Error(f'unknown device selection: {", ".join(sorted(missing))}')
            entries = [e for e in entries if e['name'] in devices]
        if decoder_models is not None:
            from devlang.rtl import fitter_models
            decoder_models.extend(fitter_models(entries))
        return catalog.pack_library(entries)
    if any('representation' in d.fields for d in tree.children):
        lower = interface if any(d.fields.get('representation') == symbol('interface')
                                 for d in tree.children) else catalog
        entries = lower.compile_tree(tree)
        if devices:
            missing = set(devices) - {e['name'] for e in entries}
            if missing:
                raise Error(f'unknown device selection: {", ".join(sorted(missing))}')
            entries = [e for e in entries if e['name'] in devices]
        return catalog.pack_library(entries)
    descriptions = models(tree)
    if devices:
        available = {name for m in descriptions for name in m['variants']}
        missing = set(devices) - available
        if missing:
            raise Error(f'unknown device selection: {", ".join(sorted(missing))}')
        for m in descriptions:
            m['variants'] = {name: options for name, options in m['variants'].items() if name in devices}
    if decoder_models is not None:
        from devlang.decoder_generic import ARCHITECTURES
        decoder_models.extend(m for m in descriptions if m['architecture'] in
                              ARCHITECTURES | {
                                  'atf750c', 'atf2500', 'atv5000', 'peel', 'pal22vp10',
                                  'gal16v8', 'gal20v8', 'gal16vp8', 'gal20vp8',
                                  'palce16v8hd', 'gal16z8', 'gal20x',
                                  'pal_g', 'pal26v12', 'pal18n8', 'pal23s8',
                                  'pal18p8', 'pal18u8', 'pal32vx10', 'ra8', 'ra10',
                                  'pls155', 'pls157', 'pls159', 'plc_v8', 'plc18',
                                  'pal_shared', 'pal_steering', 'pls100', 'pls153',
                                  'pls161', 'pls173', 'pls151', 'pal_ecl_sum',
                                  'pal_ecl_register', 'pal_ecl_complementary'} or
                              (m['architecture'] == 'native_graph' and m['mnemonic'] in
                               ('m16v8a', 'm16v8as', 'm16v8ac', 'm16v8ar',
                                'p10p8v', 'p12p6v', 'p14p4v', 'p16p2v',
                                'p16p8v', 'p16rp4v', 'p16rp6v', 'p16rp8v', 'g18v10',
                                'p1016et6', 'p1016et6lcc', 'pc508',
                                'p32r16', 'p32r16lcc', 'p64r32', 'p64r32pga')))
    return library(descriptions)


def hardware_entries(source, definitions, entries, selected, *, complete=False, decoder_models=None):
    """Replace explicitly selected catalog entries in their original slots."""
    if not isinstance(definitions, list) or not definitions:
        raise Error('hardware replacements require a nonempty list')
    positions = {entry['name']: i for i, entry in enumerate(entries)}
    seen = set()
    for definition in definitions:
        if (not isinstance(definition, dict) or set(definition) != {'file', 'devices'} or
                not isinstance(definition['file'], str)):
            raise Error('hardware replacement requires file and devices')
        names = definition['devices']
        if (not isinstance(names, list) or not names or
                any(not isinstance(name, str) or not name for name in names)):
            raise Error('hardware replacement requires nonempty device names')
        if len(set(names)) != len(names) or seen.intersection(names):
            raise Error('duplicate hardware replacement')
        seen.update(names)
        relative = Path(definition['file'])
        path = source / relative
        if (relative.is_absolute() or source.resolve() not in path.resolve().parents or
                path.suffix != '.dev'):
            raise Error('hardware file must be a .dev file inside its catalog set')
        wanted = set(names).intersection(selected) if selected else set(names)
        if not wanted:
            continue
        if not wanted <= positions.keys():
            raise Error('hardware replacement has no catalog entry: ' +
                        ', '.join(sorted(wanted - positions.keys())))
        text = path.read_text(encoding='utf-8')
        tree = parse(text, str(path))
        if any('representation' in device.fields or
               device.fields.get('architecture') == symbol('external_fitter')
               for device in tree.children):
            raise Error('hardware replacement must use a hardware description')
        compiled = catalog.entries(compile_text(text, str(path), wanted, decoder_models=decoder_models))
        if complete and {entry['name'] for entry in compiled} != wanted:
            raise Error('hardware registration did not generate every selected device')
        for entry in compiled:
            index = positions[entry['name']]
            original = entries[index]
            if complete and catalog.records(original['image'])[3][0][17] == 9:
                raise Error('hardware description cannot replace an external-fitter device')
            try:
                image = catalog.preserve_compatibility(entry['image'], original['image'], entry['name'])
            except Error as exc:
                raise Error(f'{entry["name"]}: {exc}') from exc
            entries[index] = dict(original, image=image)
    return entries


def fitter_entries(source, definitions, entries, selected, reserved, decoder_models=None):
    """Install declared fitter contracts without altering their metadata."""
    if not isinstance(definitions, list) or not definitions:
        raise Error('fitter families require a nonempty list')
    positions = {entry['name']: i for i, entry in enumerate(entries)}
    seen = set(reserved)
    for definition in definitions:
        if (not isinstance(definition, dict) or set(definition) != {'file', 'devices'} or
                not isinstance(definition['file'], str) or
                not isinstance(definition['devices'], list) or not definition['devices'] or
                any(not isinstance(n, str) or not n for n in definition['devices'])):
            raise Error('fitter family requires file and nonempty devices')
        names = definition['devices']
        if len(set(names)) != len(names) or seen.intersection(names):
            raise Error('duplicate fitter replacement')
        seen.update(names)
        relative = Path(definition['file'])
        path = source / relative
        if (relative.is_absolute() or source.resolve() not in path.resolve().parents or
                path.suffix != '.dev'):
            raise Error('fitter file must be a .dev file inside its catalog set')
        wanted = set(names).intersection(selected) if selected else set(names)
        if not wanted:
            continue
        if not wanted <= positions.keys():
            raise Error('fitter replacement has no catalog entry')
        compiled = fitter.compile_tree(parse(path.read_text(encoding='utf-8'), str(path)))
        if {e['name'] for e in compiled} != set(names):
            raise Error('fitter registration must name exactly its source devices')
        for entry in compiled:
            if entry['name'] in wanted:
                index = positions[entry['name']]
                if catalog.records(entries[index]['image'])[3][0][17] != 9:
                    raise Error('fitter description cannot replace a native device')
                entries[index] = dict(entries[index], image=entry['image'])
                if decoder_models is not None:
                    from devlang.rtl import fitter_models
                    decoder_models.extend(fitter_models([entry]))
    return entries


def interface_entries(source, directory, entries, selected, reserved):
    """Select independently registered interface families in catalog order."""
    if not isinstance(directory, str):
        raise Error('interface directory must be a name')
    folder = source / directory
    if folder.resolve().parent != source.resolve() or not folder.is_dir():
        raise Error('interfaces must be a child directory')
    positions = {entry['name']: i for i, entry in enumerate(entries)}
    seen = set(reserved)
    for registration in sorted(folder.glob('*.json')):
        if registration.resolve().parent != folder.resolve():
            raise Error('interface registration must stay inside its directory')
        definition = json.loads(registration.read_text(encoding='utf-8'))
        if (not isinstance(definition, dict) or set(definition) != {'file', 'devices'} or
                not isinstance(definition['file'], str) or
                not isinstance(definition['devices'], list) or not definition['devices'] or
                any(not isinstance(n, str) for n in definition['devices'])):
            raise Error('interface registration requires file and nonempty devices')
        names = definition['devices']
        if len(set(names)) != len(names) or seen.intersection(names):
            raise Error('duplicate interface replacement')
        seen.update(names)
        path = folder / definition['file']
        if path.resolve().parent != folder.resolve() or path.suffix != '.dev':
            raise Error('interface source must be a .dev file inside its directory')
        wanted = set(names).intersection(selected) if selected else set(names)
        if not wanted:
            continue
        if not wanted <= positions.keys():
            raise Error('interface replacement has no catalog entry')
        tree = parse(path.read_text(encoding='utf-8'), str(path))
        compiled = interface.compile_tree(tree)
        if {e['name'] for e in compiled} != set(names):
            raise Error('interface registration must name exactly its source devices')
        for entry in compiled:
            if entry['name'] in wanted:
                index = positions[entry['name']]
                entries[index] = dict(entries[index], image=entry['image'])
    return entries


def complete_catalog(source, manifest, available):
    """Require one declared generated provider for every archival mnemonic."""
    providers = set()
    for category in ('hardware', 'fitters'):
        definitions = manifest[category]
        if not isinstance(definitions, list):
            raise Error(f'complete catalog {category} must be a list')
        for definition in definitions:
            if (not isinstance(definition, dict) or set(definition) != {'file', 'devices'} or
                    not isinstance(definition['file'], str) or
                    not isinstance(definition['devices'], list) or not definition['devices'] or
                    any(not isinstance(n, str) or not n for n in definition['devices'])):
                raise Error(f'complete catalog {category} requires file and nonempty devices')
            names = definition['devices']
            relative = Path(definition['file'])
            path = source / relative
            if (relative.is_absolute() or source.resolve() not in path.resolve().parents or
                    path.suffix != '.dev' or not path.is_file()):
                raise Error('complete catalog provider must be a .dev file inside its catalog set')
            if len(names) != len(set(names)) or providers.intersection(names):
                raise Error('duplicate complete catalog provider')
            providers.update(names)
    unknown = providers - available
    if unknown:
        raise Error('complete catalog provider has no archival entry: ' + ', '.join(sorted(unknown)))
    missing = available - providers
    if missing:
        raise Error('complete catalog has no generated provider: ' + ', '.join(sorted(missing)))


def directory_entries(source, selected, depth=0, hardware=True, declared=None, decoder_models=None):
    """Compile ordered catalogs, preserving first-match precedence in sets."""
    if depth > 16:
        raise Error('catalog nesting exceeds 16')
    manifest = json.loads((source / 'manifest.json').read_text(encoding='utf-8'))
    if not isinstance(manifest, dict):
        raise Error('unsupported catalog manifest')
    format_name = manifest.get('format')
    if format_name in ('fusecraft-device-catalog-set-1', 'fusecraft-device-catalog-set-2',
                       'fusecraft-device-catalog-set-3', 'fusecraft-device-catalog-set-4',
                       'fusecraft-device-catalog-set-5'):
        complete = format_name.endswith('-5')
        expected_fields = {'format', 'catalogs', 'hardware'}
        if format_name.endswith('-3') or (format_name.endswith('-4') and 'interfaces' in manifest):
            expected_fields.add('interfaces')
        if format_name.endswith(('-4', '-5')):
            expected_fields.add('fitters')
        if not format_name.endswith('-1') and set(manifest) != expected_fields:
            raise Error('catalog set fields do not match its format')
        if format_name.endswith('-1') and 'hardware' in manifest:
            raise Error('hardware replacements require catalog set format 2')
        children = manifest.get('catalogs')
        if not isinstance(children, list) or not children:
            raise Error('catalog set requires a nonempty catalogs list')
        entries, seen, available = [], set(), set()
        for child in children:
            if not isinstance(child, str):
                raise Error('catalog name must be a directory name')
            path = source / child
            if path.resolve().parent != source.resolve() or not path.is_dir():
                raise Error('catalog must be a child directory')
            for entry in directory_entries(path, selected, depth + 1, hardware, available, decoder_models):
                if entry['name'] not in seen:
                    entries.append(entry)
                    seen.add(entry['name'])
        if declared is not None:
            declared.update(available)
        if not format_name.endswith('-1') and hardware:
            if complete:
                complete_catalog(source, manifest, available)
            if manifest['hardware'] or not complete:
                entries = hardware_entries(source, manifest['hardware'], entries, selected,
                                           complete=complete, decoder_models=decoder_models)
            reserved = {n for d in manifest['hardware'] for n in d['devices']}
            if format_name.endswith(('-4', '-5')):
                if manifest['fitters'] or not complete:
                    entries = fitter_entries(source, manifest['fitters'], entries, selected, reserved,
                                             decoder_models)
                reserved.update(n for d in manifest['fitters'] for n in d['devices'])
            if format_name.endswith(('-3', '-4')) and 'interfaces' in manifest:
                entries = interface_entries(source, manifest['interfaces'], entries, selected, reserved)
        return entries
    if manifest.get('format') != 'fusecraft-device-catalog-1':
        raise Error('unsupported catalog manifest')
    if not isinstance(manifest.get('entries'), list) or not manifest['entries']:
        raise Error('catalog manifest requires a nonempty entries list')
    entries = []
    for item in manifest['entries']:
        if (not isinstance(item, dict) or not isinstance(item.get('name'), str) or
                not isinstance(item.get('file'), str) or 'flags' not in item):
            raise Error('catalog entry requires name, file and flags')
        if declared is not None:
            declared.add(item['name'])
        if selected and item['name'] not in selected:
            continue
        path = source / item['file']
        if path.resolve().parent != source.resolve() or path.suffix != '.dev':
            raise Error('catalog file must be a .dev file inside its directory')
        compiled = catalog.compile_text(path.read_text(encoding='utf-8'), str(path))
        if len(compiled) != 1 or compiled[0]['name'] != item['name']:
            raise Error(f'{path}: mnemonic does not match catalog')
        flags = item['flags']
        if type(flags) is not int or not 0 < flags <= 255 or not flags & 1:
            raise Error(f'{path}: invalid directory flags')
        compiled[0]['flags'] = flags
        entries.extend(compiled)
    return entries


def compile_directory(source, devices=None, *, hardware=True, decoder_models=None):
    """The manifest preserves native lookup order and duplicate mnemonics."""
    selected = set(devices or [])
    entries = directory_entries(source, selected, hardware=hardware, decoder_models=decoder_models)
    missing = selected - {e['name'] for e in entries}
    if missing:
        raise Error(f'unknown device selection: {", ".join(sorted(missing))}')
    return catalog.pack_library(entries)


def write_outputs(outputs):
    """Create all destinations exclusively, removing new files on failure."""
    created = []
    try:
        with ExitStack() as stack:
            streams = []
            for path, data in outputs:
                stream = stack.enter_context(path.open('xb'))
                created.append(path)
                streams.append((stream, data))
            for stream, data in streams:
                stream.write(data)
    except BaseException:
        for path in created:
            path.unlink()
        raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='.dev file or device catalog directory')
    parser.add_argument('-o', '--output', required=True, type=Path)
    parser.add_argument('--device', action='append', help='emit only this mnemonic (repeatable; default: all)')
    parser.add_argument('--catalog-only', action='store_true',
                        help='compile a directory without its hardware replacements')
    parser.add_argument('--compare', type=Path, help='compare generated devices against this DL library')
    parser.add_argument('--report', type=Path, help='write the binary comparison as JSON (requires --compare)')
    parser.add_argument('--decoder-output', type=Path, help='also emit C decoder tables from the same models')
    args = parser.parse_args()
    if args.report and not args.compare:
        parser.error('--report requires --compare')
    try:
        decoder_models = [] if args.decoder_output else None
        imported = args.source.is_dir()
        if args.catalog_only and not imported:
            parser.error('--catalog-only requires a catalog directory')
        if imported:
            data = compile_directory(args.source, args.device, hardware=not args.catalog_only,
                                     decoder_models=decoder_models)
        else:
            source = args.source.read_text(encoding='utf-8')
            imported = any('representation' in d.fields for d in parse(source).children)
            data = compile_text(source, str(args.source), args.device, decoder_models=decoder_models)
        compare = catalog.compare_libraries if imported else compare_libraries
        report = compare(data, args.compare.read_bytes()) if args.compare else None
        # Validate before opening the destination, and never truncate a
        # source library or previous output by accident.
        outputs = [(args.output, data)]
        if args.decoder_output:
            from devlang.decoder import generate
            outputs.append((args.decoder_output, generate(decoder_models)))
        if args.report:
            outputs.append((args.report, (json.dumps(report, indent=2) + '\n').encode('utf-8')))
        write_outputs(outputs)
        print(f'{args.output}: {len(data)} bytes')
        if report is not None:
            for name, result in report.items():
                metadata = ''
                if 'compatibility_equal' in result:
                    metadata = ('; compatibility metadata ' +
                                ('match' if result['compatibility_equal'] else 'DIFFER'))
                print(f'{name}: raw bytes {"identical" if result["raw_equal"] else "differ"}; '
                      f'canonical records {"match" if result["canonical_equal"] else "DIFFER"}'
                      f'{metadata}; comparison {result["comparison_mode"].replace("_", " ")}')
            if not all(r['canonical_equal'] for r in report.values()):
                return 1
    except (Error, OSError, UnicodeError, KeyError, TypeError, json.JSONDecodeError) as exc:
        print(f'devcompile: {exc}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
