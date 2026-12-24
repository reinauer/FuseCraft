#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Write catalog descriptions for entries of an existing DL library.

Each selected entry becomes a `representation = library` description that
retains every field value and record order. With --catalog the output
directory also receives a catalog manifest recording the source library's
SHA-256 and directory positions. Every written description is compiled
again and must reproduce the entry's canonical records.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from devlang import catalog  # noqa: E402
from devlang.audit import COMPATIBILITY_FIELDS  # noqa: E402
from devlang.syntax import Error  # noqa: E402

HEADER = ('# Device library interface; field values and record order are retained.\n'
          '# Compiler modes are ABI settings, not inferred hardware properties.\n'
          'format = 1\n')


def decode(field, record):
    data = bytes(record[field.offset:field.offset + field.width])
    if field.text:
        text = data.split(b'\0', 1)[0].decode('latin1')
        if field.names:
            return '[' + ', '.join(field.names[c] for c in text) + ']'
        return json.dumps(text, ensure_ascii=False)
    value = int.from_bytes(data, 'little')
    if field.names and value in field.names:
        return field.names[value]
    return str(value)


def describe(name, image):
    # Bytes after text terminators are not retained, as in catalog
    # comparison. The round trip below rejects any other lost byte.
    sections, _ = catalog.canonical(image)
    # A mnemonic that is not an identifier (lc4064ze-tq100) is quoted.
    title = name if re.fullmatch(r'[0-9]*[A-Za-z_][A-Za-z_0-9]*', name) else json.dumps(name)
    out = [f'device {title} {{', '    representation = library', '']
    attr = sections[3][0]
    for kind, fields in catalog.ATTRIBUTES.items():
        out.append(f'    {kind} {{')
        out.extend(f'        {f.name} = {decode(f, attr)}' for f in fields)
        out.extend(['    }', ''])
    for kind, (section, fields) in catalog.TABLES.items():
        rows = sections[section]
        if not rows:
            continue
        # Compatibility metadata leads the defaults and trails the columns.
        compat = {n for _, n in COMPATIBILITY_FIELDS.get(section, ())}
        fields = ([f for f in fields if f.name in compat] +
                  [f for f in fields if f.name not in compat])
        values = [[decode(f, r) for f in fields] for r in rows]
        constant = [all(v[i] == values[0][i] for v in values) for i in range(len(fields))]
        out.append(f'    {kind} {{')
        if any(constant):
            out.append('        defaults {')
            out.extend(f'            {f.name} = {values[0][i]}'
                       for i, f in enumerate(fields) if constant[i])
            out.append('        }')
        varying = [i for i in range(len(fields)) if not constant[i]]
        varying.sort(key=lambda i: fields[i].name in compat)
        out.append('        columns = [' + ', '.join(fields[i].name for i in varying) + ']')
        out.append('        rows = [')
        out.extend('            row(' + ', '.join(v[i] for i in varying) + '),' for v in values)
        out.extend(['        ]', '    }', ''])
    out.append('}')
    text = HEADER + '\n' + '\n'.join(out) + '\n'
    rebuilt, = catalog.compile_text(text, name)
    if catalog.canonical(rebuilt['image'])[0] != sections:
        raise Error(f'{name}: description does not reproduce the entry')
    return text


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path, help='source DL library')
    parser.add_argument('-o', '--output', required=True, type=Path, help='output directory')
    parser.add_argument('--device', action='append', required=True,
                        help='mnemonic to describe (repeatable; first occurrence)')
    parser.add_argument('--catalog', action='store_true',
                        help='also write manifest.json for the selected entries')
    args = parser.parse_args()
    data = args.library.read_bytes()
    entries = catalog.entries(data)
    first = {}
    for e in entries:
        first.setdefault(e['name'], e)
    missing = [n for n in args.device if n not in first]
    if missing:
        sys.exit('not in library: ' + ', '.join(missing))
    if len(set(args.device)) != len(args.device):
        sys.exit('duplicate --device')
    args.output.mkdir(parents=True, exist_ok=True)
    selected = sorted((first[n] for n in args.device), key=lambda e: e['index'])
    texts = {e['name']: describe(e['name'], e['image']) for e in selected}
    targets = [args.output / f'{name}.dev' for name in texts]
    if args.catalog:
        targets.append(args.output / 'manifest.json')
    existing = [str(t) for t in targets if t.exists()]
    if existing:
        sys.exit('refusing to overwrite: ' + ', '.join(existing))
    for name, text in texts.items():
        (args.output / f'{name}.dev').write_text(text, encoding='utf-8')
    if args.catalog:
        manifest = dict(format='fusecraft-device-catalog-1',
                        source_sha256=hashlib.sha256(data).hexdigest(),
                        entries=[dict(name=e['name'], occurrence=1, file=f'{e["name"]}.dev',
                                      directory_index=e['index'], flags=e['flags'])
                                 for e in selected])
        (args.output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n',
                                                   encoding='utf-8')
    print(f'{len(texts)} descriptions written to {args.output}')


if __name__ == '__main__':
    try:
        main()
    except Error as exc:
        sys.exit(f'devdecompile: {exc}')
