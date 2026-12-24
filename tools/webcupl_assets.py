# SPDX-License-Identifier: BSD-2-Clause
"""Stage static browser data using the same library field definitions."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil

from devlang.catalog import ATTRIBUTES, entries, records

root = Path(__file__).resolve().parent.parent


def stage_tools(source, destination):
    """Use .js for browser modules on hosts with standard MIME mappings."""
    destination.mkdir(parents=True, exist_ok=True)
    modules = sorted(source.glob('*.mjs'))
    replacements = {f'./{path.name}': f'./{path.stem}.js' for path in modules}
    for path in sorted(source.iterdir()):
        if path.is_dir():
            # Preserve the synthesis runtime's relative assets, never caches.
            if path.name in ('yosys', 'ghdl'):
                shutil.copytree(path, destination / path.name, dirs_exist_ok=True)
            continue
        if not path.is_file():
            continue
        if path.suffix != '.mjs':
            shutil.copyfile(path, destination / path.name)
            continue
        text = path.read_text()
        for original, replacement in replacements.items():
            for quote in ('"', "'"):
                text = text.replace(f'{quote}{original}{quote}',
                                    f'{quote}{replacement}{quote}')
        (destination / f'{path.stem}.js').write_text(text)


def stage_data(library, destination):
    catalog = {}
    for entry in entries(library.read_bytes()):
        attributes = records(entry['image'])[3][0]

        def value(group, name):
            field = next(f for f in ATTRIBUTES[group] if f.name == name)
            return int.from_bytes(attributes[field.offset:field.offset + field.width], 'little')

        name = entry['name'].lower()
        surface = name.endswith(('lcc', 'plcc', 'jlcc', 'pga')) or any(
            kind in name for kind in ('plcc', 'tqfp', 'pqfp', 'qfp'))
        catalog[name] = dict(pins=value('package', 'pins'), fuses=value('fuses', 'count'),
                             terms=value('compiler', 'product_rows'),
                             package='LCC / PLCC' if surface else 'DIP / Standard')
    destination.mkdir(parents=True, exist_ok=True)
    (destination / 'devices.json').write_text(json.dumps(catalog, separators=(',', ':')) + '\n')
    examples = destination / 'examples'
    examples.mkdir(exist_ok=True)
    for name in ('counter.pld', 'counter.si', 'gates.pld', 'gates.si'):
        shutil.copyfile(root / 'doc/help/examples' / name, examples / name)


def offline_manifest(destination):
    """Pin a complete static build, including its worker, to one content ID."""
    template = (root / 'src/webcupl/service-worker.js').read_text()
    version = re.search(r'project\(fusecraft\s+VERSION\s+([0-9.]+)',
                        (root / 'CMakeLists.txt').read_text()).group(1)
    index = destination / 'index.html'
    # Exclude our own previous marker so regeneration is reproducible.
    html = re.sub(r'<meta name="fusecraft-build" content="[0-9a-f]+">\n?', '', index.read_text())
    if '</head>' not in html:
        raise ValueError('The static application has no HTML head')
    excluded = {'service-worker.js', 'offline-manifest.json', '_headers', '_redirects', 'CNAME'}
    files = sorted(path for path in destination.rglob('*')
                   if path.is_file() and path.name not in excluded and not path.name.startswith('.'))

    def describe(path, content=None):
        relative = path.relative_to(destination).as_posix()
        asset = dict(path=relative,
                     sha256=hashlib.sha256(path.read_bytes() if content is None else content).hexdigest())
        # Synthesis is a large optional toolchain, cached after first use.
        # Its source archives need not be fetched merely to open a project.
        if relative.startswith(('wasm/yosys/', 'wasm/ghdl/')):
            asset['optional'] = True
        return asset

    normalized = [describe(path, html.encode() if path == index else None) for path in files]
    identity = json.dumps(dict(version=version, assets=normalized, worker=template), sort_keys=True)
    build = hashlib.sha256(identity.encode()).hexdigest()
    index.write_text(html.replace('</head>', f'<meta name="fusecraft-build" content="{build}">\n</head>'))
    release = dict(version=version, build=build, assets=[describe(path) for path in files])
    serialized = json.dumps(release, separators=(',', ':'))
    marker = '/* FUSECRAFT_RELEASE */ null'
    if template.count(marker) != 1:
        raise ValueError('The service worker release marker is missing or repeated')
    (destination / 'service-worker.js').write_text(template.replace(marker, serialized))
    (destination / 'offline-manifest.json').write_text(serialized + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path, nargs='?')
    parser.add_argument('destination', type=Path, nargs='?')
    parser.add_argument('--offline', type=Path, help='Generate offline assets after the complete static build')
    parser.add_argument('--tools', type=Path, nargs=2, metavar=('SOURCE', 'DESTINATION'),
                        help='Stage the browser tool modules with .js filenames')
    args = parser.parse_args()
    if args.tools:
        if args.library or args.destination or args.offline:
            parser.error('--tools takes only the source and destination directories')
        stage_tools(*args.tools)
    elif args.offline:
        if args.library or args.destination:
            parser.error('--offline takes only the static build directory')
        offline_manifest(args.offline)
    elif args.library and args.destination:
        stage_data(args.library, args.destination)
    else:
        parser.error('Specify a library and destination, or --offline DIRECTORY')


if __name__ == '__main__':
    main()
