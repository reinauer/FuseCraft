#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Register-bank OE equations select hardware modes in all three sequencers."""
import copy
import itertools
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog
from defects import fuses

# Signetics PLS155 programming table; Data I/O Logic Diagram Package
# (September 1990), F157/F159 numbered diagrams, printed pages 49/50.
PROFILES = {
    'f155': (list(range(14, 18)), [2104, 2104, 2106, 2106], 2103),
    'f157': (list(range(13, 19)), [2106] * 4 + [2104] * 2, 2103),
    'f159': (list(range(12, 20)), [2104] * 4 + [2106] * 4, 2099),
}


def expected_map(name, kind, choices):
    pins, enables, mode_last = PROFILES[name]
    bits = [0] * 2108
    for fuse in (2091, 2105, 2107):
        bits[fuse] = 1
    bits[:54] = [1] * 54
    bits[1] = 0                         # Register input is complemented a.
    for mc in range(len(pins)):
        bits[52 - 2 * mc] = 0
    if kind == 'jk':
        bits[54:108] = [1] * 54
        bits[54 + 3] = 0               # K receives complemented b.
        for mc in range(len(pins)):
            bits[54 + 53 - 2 * mc] = 0
            bits[mode_last - mc] = 1
    for first, choice in choices.items():
        bits[first:first + 2] = [choice & 1, choice >> 1]
    return bits


def main():
    bindir = Path(sys.argv[1]).resolve()
    default = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(default.parent))
    env.pop('LIBCUPL', None)
    checks = maps = vectors_count = 0
    archival = devcompile.compile_directory(ROOT / 'devices', list(PROFILES),
                                           hardware=False)
    with tempfile.TemporaryDirectory(prefix='pls-bank-enable-') as temp:
        work = Path(temp)
        archive = work / 'archive.dl'
        archive.write_bytes(archival)
        libraries = [default, archive]

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work,
                               env=env, text=True, capture_output=True,
                               timeout=30)
            checks += 1
            text = p.stdout + p.stderr
            assert p.returncode == expected, (tool, args, p.returncode, text)
            return text

        def source(name, kind='d', inverted=0, equations=None, reverse=False):
            pins = PROFILES[name][0]
            declarations = [(p, f'q{i}') for i, p in enumerate(pins)]
            if reverse:
                declarations.reverse()
            body = (f'Name test;Device {name};pin 1=clk;pin 2=a;pin 3=b;'
                    f'pin 11={"!" if inverted else ""}enable;')
            body += ''.join(f'pin {p}={q};' for p, q in declarations)
            for i in range(len(pins)):
                body += f'q{i}.d=a;' if kind == 'd' else f'q{i}.j=a;q{i}.k=b;'
            for i, expression in (equations or {}).items():
                body += f'q{i}.oe={expression};'
            return body

        def compile_body(body, library, flags='-jam0', expected=0):
            for suffix in ('abs', 'jed', 'sim'):
                (work / f'test.{suffix}').unlink(missing_ok=True)
            (work / 'test.pld').write_text(body.replace(';', ';\n'))
            text = run('cupl', [flags, '-u', library, 'test.pld'], expected)
            if expected:
                assert not (work / 'test.abs').exists(), text
                assert not (work / 'test.jed').exists(), text
            return text

        def simulate(name, kind, inverted, choices, library):
            nonlocal vectors_count
            pins, enables, _ = PROFILES[name]
            q = 0
            vectors = []
            for a, b, enable in itertools.product((0, 1), repeat=3):
                for clk in (0, 1):
                    if clk:
                        j, k = 1 - a, 1 - b
                        q = j if kind == 'd' else int((j and not q) or (not k and q))
                    outputs = ''
                    for first in enables:
                        mode = choices.get(first, 2)
                        on = mode == 1 or (mode == 2 and enable == inverted)
                        outputs += 'HL'[q] if on else 'Z'
                    vectors.append(f'{clk}{a}{b}{enable}{outputs}')
            outputs = ''.join('HL'[q] if choices.get(first, 2) == 1 else
                              'Z' if choices.get(first, 2) == 3 else 'X'
                              for first in enables)
            vectors.append('000X' + outputs)
            order = 'clk,a,b,enable,' + ','.join(f'q{i}' for i in range(len(pins)))
            (work / 'test.si').write_text('ORDER:' + order + ';\nVECTORS:\n' +
                                         '\n'.join(vectors) + '\n')
            # Check the compiled equation and decoded fuse-map paths.
            for flags in ('-l', '-fl'):
                run('csim', [flags, '-u', library, 'test'])
                vectors_count += len(vectors)

        for name, (pins, enables, _) in PROFILES.items():
            for library, kind, inverted, mc, choice in itertools.product(
                    libraries, ('d', 'jk'), (0, 1), range(len(pins)), (1, 2, 3)):
                expression = {1: "'b'1", 2: 'enable' if inverted else '!enable',
                              3: "'b'0"}[choice]
                choices = {enables[mc]: choice}
                body = source(name, kind, inverted, {mc: expression})
                compile_body(body, library)
                assert fuses(work / 'test.jed') == expected_map(name, kind, choices), body
                maps += 1
                simulate(name, kind, inverted, choices, library)

            # An omitted selector stays pin-controlled. Repeated compatible
            # requests, reversed declarations and independent banks agree.
            for equations, choices in [
                    ({}, {}),
                    ({0: "'b'0", len(pins)-1: "'b'1"}, {enables[0]: 3, enables[-1]: 1}),
                    ({i: "'b'1" for i in range(len(pins))}, {2104: 1, 2106: 1}),
                    ({0: 'a # !a'}, {enables[0]: 1}),
                    ({0: 'a & !a'}, {enables[0]: 3}),
                    ({0: '(!enable & a) # (!enable & !a)'}, {enables[0]: 2})]:
                for reverse in (False, True):
                    body = source(name, equations=equations, reverse=reverse)
                    compile_body(body, default)
                    assert fuses(work / 'test.jed') == expected_map(name, 'd', choices), body
                    maps += 1
                    simulate(name, 'd', 0, choices, default)

            # Field aliases retain the physical input and its declaration
            # polarity; arbitrary renaming does not change the selector.
            for inverted in (0, 1):
                expression = 'gate' if inverted else '!gate'
                body = source(name, inverted=inverted,
                              equations={0: expression})
                body = body.replace('q0.oe=', 'FIELD gate=[enable];q0.oe=')
                compile_body(body, default)
                assert fuses(work / 'test.jed') == expected_map(name, 'd', {})
                maps += 1
                simulate(name, 'd', inverted, {}, default)

            # The B-pad enable remains an independent AND product, even
            # while a register bank is disabled. These are the B0 row and
            # polarity coordinates in the numbered programming diagrams.
            b_column, b_first, b_polarity = {
                'f155': (41, 1728, 2099), 'f157': (39, 1761, 2097),
                'f159': (37, 1728, 2103)}[name]
            for expression in ("'b'0", "'b'1", 'b', '!b'):
                body = source(name, equations={0: "'b'0"})
                body += f'pin 6=pad;pad=!a;pad.oe={expression};'
                compile_body(body, default)
                expected = expected_map(name, 'd', {enables[0]: 3})
                expected[b_column] = 0
                expected[b_polarity] = 1
                if expression != "'b'0":
                    expected[b_first:b_first+33] = [1] * 33
                    if expression in ('b', '!b'):
                        expected[b_first + (2 if expression == 'b' else 3)] = 0
                assert fuses(work / 'test.jed') == expected, body
                maps += 1
                vectors = []
                for a, b, enable in itertools.product((0, 1), repeat=3):
                    on = expression == "'b'1" or (expression == 'b' and b) or (
                        expression == '!b' and not b)
                    vectors.append(f'0{a}{b}{enable}Z'+('HL'[a] if on else 'Z'))
                (work / 'test.si').write_text('ORDER:clk,a,b,enable,q0,pad;\nVECTORS:\n'+
                                             '\n'.join(vectors)+'\n')
                for flags in ('-l', '-fl'):
                    run('csim', [flags, '-u', default, 'test'])
                    vectors_count += len(vectors)

            sibling = next(i for i in range(1, len(pins)) if enables[i] == enables[0])
            # The requesting pin need not itself have a register equation.
            body = source(name, equations={0: "'b'0"}).replace('q0.d=a;', '')
            compile_body(body, default)
            expected = expected_map(name, 'd', {enables[0]: 3})
            expected[52] = 1
            assert fuses(work / 'test.jed') == expected
            maps += 1
            (work / 'test.si').write_text(f'ORDER:clk,a,enable,q{sibling};\n'
                                         'VECTORS:\n000Z\n100Z\n011Z\n111Z\n')
            for flags in ('-l', '-fl'):
                run('csim', [flags, '-u', default, 'test'])
                vectors_count += 4
            for flags in ('-am0', '-jm0', '-jam2'):
                for inverted in (0, 1):
                    for expression in ('a', '!a', 'a # enable', 'a & !enable',
                                       '!enable' if inverted else 'enable'):
                        text = compile_body(source(name, inverted=inverted,
                                                   equations={0: expression}),
                                            default, flags, 1)
                        assert 'feature not supported by this device' in text, text
                for left, right in [("'b'0", "'b'1"), ("'b'1", '!enable'),
                                    ('!enable', "'b'0")]:
                    for reverse in (False, True):
                        text = compile_body(source(name, equations={0: left, sibling: right},
                                                   reverse=reverse), default, flags, 1)
                        assert 'conflicting usage of pinnode' in text, text

        # A symbol's spelling does not make an ordinary input the dedicated
        # enable. Keep the original part/header/node admission boundaries.
        body = source('f159', equations={0: '!enable'})
        text = compile_body(body.replace('pin 11=enable', 'pin 4=enable'), default,
                            expected=1)
        assert 'feature not supported by this device' in text
        entry = next(e for e in catalog.entries(archival) if e['name'] == 'f159')
        original = catalog.records(entry['image'])
        mutants = []
        for offset in (8, 17, 21):
            records = copy.deepcopy(original)
            records[3][0][offset] ^= 1
            mutants.append(('f159', records))
        mutants.append(('f159other', copy.deepcopy(original)))
        for offset in (5, 7, 10, 27, 36):
            records = copy.deepcopy(original)
            for node in records[7]:
                if node[4] == 2 and int.from_bytes(node[2:4], 'little') == 12:
                    node[offset] ^= 1
            mutants.append(('f159', records))
        for offset in (2, 5, 10, 27, 31, 36):
            records = copy.deepcopy(original)
            for node in records[7]:
                if node[4] == 14 and int.from_bytes(node[:2], 'little') == 11:
                    node[offset] ^= 1
            mutants.append(('f159', records))
        for name, records in mutants:
            custom = work / 'mutant.dl'
            custom.write_bytes(catalog.pack_library([dict(entry, name=name,
                                                image=binary.image(records))]))
            text = compile_body(body.replace('Device f159;', f'Device {name};'),
                                custom, '-am0', 1)
            assert 'invalid input' in text, text

        # Explicit requests replace both selector bits, even with another
        # initial mode. Omitted banks keep all of their initialization bits.
        for entry in catalog.entries(archival):
            name = entry['name']
            first = PROFILES[name][1][0]
            for initial, selected in itertools.product(range(4), (None, 1, 2, 3)):
                records = catalog.records(entry['image'])
                for fuse in (2104, 2106):
                    records[9].append(struct.pack('<IIB', fuse, fuse, initial & 1))
                    records[9].append(struct.pack('<IIB', fuse+1, fuse+1, initial >> 1))
                custom = work / 'initialized.dl'
                custom.write_bytes(catalog.pack_library([dict(entry,
                                                    image=binary.image(records))]))
                equations = {} if selected is None else {0: {
                    1: "'b'1", 2: '!enable', 3: "'b'0"}[selected]}
                compile_body(source(name, equations=equations), custom)
                choices = {2104: initial, 2106: initial}
                if selected is not None:
                    choices[first] = selected
                assert fuses(work / 'test.jed') == expected_map(name, 'd', choices)
                maps += 1
    print(f'PASS: {maps} complete maps, {vectors_count} ABS/JEDEC vectors, '
          f'{checks} compiler/simulator checks')


if __name__ == '__main__':
    main()
