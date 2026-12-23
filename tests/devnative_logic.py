#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit native logic families and compare complete native compiler maps."""
import json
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
from defects import fuses

# The reviewed record changes are power-up states. The Intel 85C508
# guarantees no output state at power-up (Intel 1989 Microcomputer
# Programmable Logic Handbook, pp. 3-38 to 3-44), so its header says
# unknown instead of the catalog's low. MMI MegaPAL registers "power up to
# a logic LOW" (MMI 1986 PAL/PLE Handbook, p. 2-119), where the catalog
# says unknown.
POWER_UP = 49
REVIEWED = {'pc508': (0, 1), 'p32r16': (1, 0), 'p32r16lcc': (1, 0),
            'p64r32': (1, 0), 'p64r32pga': (1, 0)}


def reviewed(name, image):
    """The archival image of a reviewed generated image."""
    if name not in REVIEWED:
        return image
    generated, archival = REVIEWED[name]
    records = catalog.records(image)
    assert records[3][0][POWER_UP] == generated, f'{name} power-up must be reviewed'
    records[3][0][POWER_UP] = archival
    return binary.image(records)

# Independently exercised starting designs keep every family represented,
# including devices with only bidirectional inputs or latch outputs.
SMOKE = {'ep1200': (33, 24, 0, 6),
 'ep1800': (13, 2, 0, 6),
 'ep300': (1, 19, 0, 6),
 'ep312': (1, 11, 0, 7),
 'ep312lcc': (2, 13, 0, 7),
 'ep320': (1, 19, 0, 6),
 'ep324': (1, 4, 0, 7),
 'ep324lcc': (2, 5, 0, 7),
 'ep600': (2, 22, 0, 6),
 'ep600lcc': (3, 26, 0, 6),
 'ep900': (2, 36, 0, 6),
 'ep900lcc': (3, 40, 0, 6),
 'f48n22': (1, 68, 0, 1),
 'f529': (2, 18, 0, 1),
 'g18v10': (1, 19, 0, 6),
 'gds22': (2, 1, 0, 7),
 'm16v8a': (2, 19, 0, 7),
 'm16v8ac': (1, 19, 0, 7),
 'm16v8ar': (2, 19, 0, 7),
 'm16v8as': (1, 19, 0, 7),
 'p14r21': (3, 22, 1, 4),
 'p22ip6': (1, 21, 0, 7),
 'p32r16': (11, 4, 1, 7),
 'p32r16lcc': (12, 4, 1, 7),
 'p64r32': (1, 71, 1, 7),
 'p64r32pga': (1, 74, 1, 7),
 'pc224': (1, 22, 0, 6),
 'pc224lcc': (2, 26, 0, 6),
 'pc508': (2, 18, 28, 1),
 'pc960': (9, 24, 28, 2),
 'plx448': (11, 23, 0, 6),
 'xl78c800': (1, 23, 0, 7)}

FUNCTIONS = {0: '', 1: '.d', 8: '.s', 10: '.j', 27: '.t', 28: '.l'}


def candidates(image, smoke):
    rows = catalog.records(image)
    pins = rows[3][0][8]
    primary, output, function, polarity = smoke
    signals = sorted({int.from_bytes(r[2:4], 'little') for r in rows[6]
                      if r[4] == 0 and r[5] in (0, 7, 11, 12, 16, 22, 23) and
                      0 < int.from_bytes(r[2:4], 'little') <= pins})
    modes = sorted({(int.from_bytes(r[2:4], 'little'), r[4], r[5]) for r in rows[7]
                    if r[4] in FUNCTIONS and int.from_bytes(r[2:4], 'little') > 0})
    result = {(primary, output, function, polarity, 'a')}
    for source in signals:
        if source != output:
            result.update((source, output, function, polarity, expression) for expression in ('a', '!a'))
    for target, state, kind in modes:
        source = next((p for p in signals if p != target), None)
        if source is not None:
            result.update((source, target, state, kind, expression)
                          for expression in ('a', '!a', '0', '1'))
    return sorted(result)


def design(name, pins, case):
    source, target, function, polarity, expression = case
    declaration = 'PIN' if target <= pins else 'PINNODE'
    body = (f'Name test; Device {name}; PIN {source}=a; '
            f'{declaration} {target}={"!" if polarity in (1, 5, 6) else ""}q; '
            f'q{FUNCTIONS[function]}={expression};')
    if function in (8, 10):
        body += f'q{ ".r" if function == 8 else ".k"}=!({expression});'
    return body + '\n'


def main():
    bindir = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else None
    manifest = json.loads((ROOT / 'devices/manifest.json').read_text())
    definitions = [entry for entry in manifest['hardware'] if entry['file'].startswith('families/native_logic_')]
    assert {name for entry in definitions for name in entry['devices']} == set(SMOKE)
    standalone = []
    for definition in definitions:
        path = ROOT / 'devices' / definition['file']
        entries = catalog.entries(devcompile.compile_text(path.read_text(), str(path)))
        assert [e['name'] for e in entries] == definition['devices']
        standalone.extend(entries)
    names = sorted(SMOKE)
    archive = catalog.entries(devcompile.compile_directory(ROOT / 'devices', names, hardware=False))
    default = catalog.entries(devcompile.compile_directory(ROOT / 'devices', names))
    old = {e['name']: e for e in archive}
    generated = {e['name']: e for e in standalone}
    current = {e['name']: e for e in default}
    for name in names:
        assert reviewed(name, generated[name]['image']) == old[name]['image'], ('standalone image changed', name)
        assert reviewed(name, current[name]['image']) == old[name]['image'], ('default image changed', name)
        assert current[name]['flags'] == old[name]['flags'], ('directory flags changed', name)
    if bindir is None:
        print(f'PASS: {len(names)} native logic images preserve every archival byte '
              'apart from reviewed power-up states')
        return
    extension = '.exe' if os.name == 'nt' else ''
    env = dict(os.environ, FUSECRAFT_SHARE=str(bindir.parent / 'share/fusecraft'))
    env.pop('LIBCUPL', None)
    checks = maps = rejected = 0
    with tempfile.TemporaryDirectory(prefix='devnative-logic-') as temporary:
        work = Path(temporary)
        libraries = []
        for label, entries in [('archive', archive), ('standalone', standalone), ('default', default)]:
            path = work / (label + '.dl')
            path.write_bytes(catalog.pack_library(entries))
            folder = work / label
            folder.mkdir()
            libraries.append((path, folder))
        for name in names:
            loaded = []
            for library, folder in libraries:
                image = folder / 'loaded.image'
                p = subprocess.run([str(bindir / ('devlib_read_test' + extension)), str(library), name, str(image)],
                                   capture_output=True, text=True, timeout=30)
                assert p.returncode == 0, (name, p.stdout, p.stderr)
                loaded.append(image.read_bytes())
                checks += 1
            assert loaded[1] == loaded[2], ('native reader image changed', name)
            changed = sum(x != y for x, y in zip(loaded[0], loaded[1]))
            assert len(loaded[0]) == len(loaded[1]) and changed == (name in REVIEWED), name
            header = catalog.records(old[name]['image'])[3][0]
            nfuses = struct.unpack_from('<I', header, 21)[0]
            successes = 0
            for case in candidates(old[name]['image'], SMOKE[name]):
                body = design(name, header[8], case)
                results = []
                for library, folder in libraries:
                    (folder / 'test.pld').write_text(body)
                    jedec = folder / 'test.jed'
                    jedec.unlink(missing_ok=True)
                    p = subprocess.run([str(bindir / ('cupl' + extension)), '-jam0', '-u', str(library), 'test.pld'],
                                       cwd=folder, env=env, capture_output=True, text=True, timeout=30)
                    diagnostics = re.findall(r'\[([0-9a-fA-F]{6})\]', p.stdout + p.stderr)
                    bits = fuses(jedec) if p.returncode == 0 and jedec.exists() else None
                    if bits is not None:
                        assert len(bits) == nfuses, (name, case, 'truncated map', len(bits), nfuses)
                    results.append((p.returncode, diagnostics, bits))
                    checks += 1
                assert results[0] == results[1] == results[2], ('compiler behavior changed', name, case)
                if results[0][2] is None:
                    rejected += 1
                else:
                    successes += 1
                    maps += 3
            assert successes, ('family has no successful native design', name)
            print(f'{name}: {successes} designs match every fuse across three libraries', flush=True)
    print(f'PASS: {len(names)} native logic families, {maps} complete maps, '
          f'{rejected} matching rejected designs and {checks} native checks')


if __name__ == '__main__':
    main()
