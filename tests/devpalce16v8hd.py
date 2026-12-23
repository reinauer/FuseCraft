#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check HD family records, fuse encodings and native compiler/simulator paths."""
import hashlib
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
from devlang import binary, catalog, model, syntax
from defects import fuses

OUTPUTS = [23, 22, 20, 19, 16, 15, 14, 13]
PLCC = [2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
        16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]
COLUMNS = {
    'registered': [2, 23, 3, 22, 4, 20, 5, 19, 6, 16, 7, 15, 8, 14, 9, 13],
    'complex': [2, 1, 3, 22, 4, 20, 5, 19, 6, 16, 7, 15, 8, 14, 9, 10],
    'simple': [2, 1, 3, 23, 4, 22, 5, 20, 6, 15, 7, 14, 8, 13, 9, 10],
}


def u16(row, offset=0):
    return struct.unpack_from('<H', row, offset)[0]


def compare_records(actual, original, h, originals):
    name, mode = h['mnemonic'], h['mode']
    plcc, automatic = name.endswith('lcc'), mode == 'automatic'
    mode = 'registered' if automatic else mode
    a, b = map(catalog.records, (catalog.preserve_compatibility(actual, original), original))

    def change(row, offset, before, after, code='B'):
        assert struct.unpack_from('<' + code, row, offset)[0] == before, (name, offset)
        struct.pack_into('<' + code, row, offset, after)

    change(b[3][0], 0, 3 if plcc else 4, 1, 'H')
    change(b[3][0], 10, 8, 0)  # inactive PROM operand
    if mode != 'registered' and not plcc:
        change(b[3][0], 49, 1, 0)  # no active output registers
    if mode == 'registered' and plcc:
        change(b[3][0], 49, 0, 1)  # both packages reset Q low
    if automatic and plcc:
        change(b[3][0], 39, 25, 33, 'H')  # include eight output-buffer arrays
        change(b[3][0], 47, 0, 2)  # same polarity as the registered body
        change(b[3][0], 62, 2048, 2056, 'I')
    for row in b[6]:
        if name == 'g16v8hslcc' and u16(row) == 16 and u16(row, 2) == 20:
            change(row, 2, 20, 12, 'H')  # pin-10 input through the package map
        if automatic and row[4] == 0:
            if row[5] == 12:
                change(row, 5, 12, 5)  # populate the registered clock input
            elif row[5] == 13:
                change(row, 5, 13, 9)  # populate the registered output enable
            elif row[11] == 0 and struct.unpack_from('<I', row, 12)[0]:
                change(row, 10, 0, 1)  # populate bypass selection operands
                change(row, 11, 0, 1)
        if mode == 'registered' and row[4] == 52 and (plcc or automatic):
            change(row, 5, 7, 16)  # driven pad feedback, as in the DIP view
    if automatic:
        fixed = catalog.records(originals['g16v8hms' + ('lcc' if plcc else '')])
        assert b[9] == [fixed[9][i] for i in (0, 2, 3, 4)]
        b[9] = fixed[9]  # initialize the populated registered body
        assert b[10] == []
        b[10] = fixed[10]
    if mode == 'complex':
        change(b[9][4], 8, 0, 1)  # SG1 selects complex mode

    # Generate latch connections from their physical sources. Every added
    # endpoint is enumerated here; all other connection bytes must match.
    physical = lambda p: PLCC[p - 1] if plcc else p
    sources = COLUMNS[mode]
    ordered = [1] + [p for p in sources if p != 1]
    lines = {physical(p): i for i, p in enumerate(ordered, 1)}
    group = {'registered': 10, 'complex': 9, 'simple': 1}[mode]
    missing = []
    if mode != 'registered' and (mode == 'complex' or plcc):
        missing += [1, 10]
    if plcc:
        missing += [p for p in sources if p in OUTPUTS]
    if plcc and mode == 'simple':
        for p in sources:
            if p in OUTPUTS:
                b[10].append(bytearray(binary.record(13, binary.LINK_FIELDS,
                    dict(line=lines[physical(p)], pin=physical(p), extension=52,
                         group=group, source_pin=1))))
    for row in b[10]:
        if u16(row, 5) not in (24, 29, 52):
            continue
        old_line, p = u16(row), u16(row, 2)
        # Catalog LE and complex input links use registered line numbers;
        # the simple PLCC view retained the same eight stale input links.
        reference_pin = PLCC.index(p) + 1 if plcc else p
        expected = (6 if u16(row, 5) == 29 else
                    2 * (reference_pin - 1) if reference_pin in range(2, 10) and
                    (mode == 'complex' or (mode == 'simple' and plcc)) else lines[p])
        assert old_line == expected, (name, reference_pin, old_line, expected)
        struct.pack_into('<H', row, 0, lines[p])
    for p in missing:
        assert not any(u16(r, 2) == physical(p) and u16(r, 5) == 24 for r in b[10])
        b[10].append(bytearray(binary.record(13, binary.LINK_FIELDS,
            dict(line=lines[physical(p)], pin=physical(p), extension=24,
                 group=group, source_pin=1))))
    a[10], b[10] = sorted(a[10]), sorted(b[10])

    # Freeze the reviewed source plot programs, rather than excluding any
    # arbitrary plot bytes. Native checks below validate every generated
    # array row, control address/value and package-specific pin label.
    if automatic:
        assert b[8] == []
    else:
        digest = ('fb565a303b5c7d16a9394baf891b6a2f34feff119702ed0fd6701e3e6f63a954'
                  if plcc else '0996fb0fa30293a8a377d7b384c17d49bf0649ac9304eef92db8ad47ea9309e1')
        assert hashlib.sha256(b''.join(b[8])).hexdigest() == digest
    a[8] = b[8]
    assert b[11] == [bytes(24)]
    b[11] = []
    assert a == b, (name, [i for i in range(13) if a[i] != b[i]])


def check_plot(doc, bits, pins):
    assert list(map(int, re.findall(r'Pin #\s*(\d+)', doc))) == pins
    rows = re.findall(r'^\s*(\d{5})\s+([x-]{32})\s*$', doc, re.M)
    assert [int(address) for address, _ in rows] == list(range(0, 2048, 32))
    for address, row in rows:
        assert [int(v == '-') for v in row] == bits[int(address):int(address) + 32]
    for label, addresses in [('SG0', [2192]), ('SG1', [2193]), ('SL2', [2194]),
                              ('Pol', range(2048, 2056)), ('SL0', range(2120, 2128)),
                              ('SL3', range(2202, 2210)), ('SL4', range(2210, 2218)),
                              ('SL5', range(2218, 2226))]:
        # Global labels precede their address; per-cell labels follow it.
        pattern = (rf'{label}\s+(\d{{5}})\s+([x-]+)' if label in ('SG0', 'SG1', 'SL2')
                   else rf'(\d{{5}})\s+{label}\s+([x-]+)')
        values = re.findall(pattern, doc)
        assert [int(address) for address, _ in values] == list(addresses), (label, values)
        for address, value in values:
            assert [int(v == '-') for v in value] == bits[int(address):int(address) + len(value)]


def main():
    bindir = Path(sys.argv[1]).resolve()
    env = dict(os.environ, FUSECRAFT_SHARE=str(bindir.parent / 'share/fusecraft'))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    source = (ROOT / 'devices/families/palce16v8hd.dev').read_text()
    hardware = devcompile.compile_text(source)
    generated = {e['name']: e['image'] for e in catalog.entries(hardware)}
    original = devcompile.compile_directory(ROOT / 'devices', generated, hardware=False)
    originals = {e['name']: e['image'] for e in catalog.entries(original)}
    descriptions = {h['mnemonic']: h for h in model.models(syntax.parse(source))}
    assert set(generated) == {n + s for n in ('g16v8h', 'g16v8hms', 'g16v8hma', 'g16v8hs')
                              for s in ('', 'lcc')}
    for name, h in descriptions.items():
        assert set(h['fuse_owners']) == set(range(2226))
        compare_records(generated[name], originals[name], h, originals)
    rejected = 0
    for before, after in [
            ('columns = 32', 'columns = 31'), ('first_row = 8', 'first_row = 0'),
            ('polarity_fuse = 2049', 'polarity_fuse = 2048'),
            ('cell_mode_fuse = 2121', 'cell_mode_fuse = 2119'),
            ('type_fuse = 2219', 'type_fuse = 2218'), ('buffer_fuse = 2211', 'buffer_fuse = 2219'),
            ('registered = 2\n', 'registered = 0\n'), ('complex = 3\n', 'complex = 1\n'),
            ('fuses = [2194..2201]', 'fuses = [2195..2202]'),
            ('true_columns = [2, 6, 10', 'true_columns = [0, 6, 10'),
            ('enable = pin(4)', 'enable = pin(3)'), ('transparent = high', 'transparent = low'),
            ('bypass = 1', 'bypass = 0'), ('d = 1', 'd = 0'),
            ('open_drain = 0', 'open_drain = 1'), ('type = register_type', 'type = d'),
            ('ground = [12, 17, 21]', 'ground = [12, 17, 20]'),
            ('unconnected = [1, 8, 15, 22]', 'unconnected = [1, 8, 15, 21]'),
            ('physical = [2, 3, 4, 5', 'physical = [2, 2, 4, 5'),
            ('complex = g16v8hma\n', 'complex = g16v8hms\n')]:
        assert before in source, before
        try:
            devcompile.compile_text(source.replace(before, after, 1))
        except syntax.Error:
            rejected += 1
        else:
            raise AssertionError(('invalid family accepted', after))
    cases = 0
    with tempfile.TemporaryDirectory(prefix='devpalce16v8hd-') as tmp:
        root = Path(tmp)
        libraries = {kind: root / (kind + '.dl') for kind in ('hardware', 'catalog')}
        libraries['hardware'].write_bytes(hardware)
        libraries['catalog'].write_bytes(original)

        def run(tool, args, work, expected=0):
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            r = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=20)
            assert r.returncode == expected, (work.name, args, r.stdout, r.stderr)
            return r.stdout + r.stderr

        def check(name, label, body, mode, order=None, vectors=None, simulate=True):
            nonlocal cases
            maps = []
            for kind, library in libraries.items():
                work = root / f'{name}-{label}-{kind}'
                work.mkdir()
                (work / 'test.pld').write_text(f'Name test; Partno HDTEST12; Device {name};\n' + body)
                run('cupl', ['-jaxfm1', '-u', library, 'test.pld'], work)
                bits = fuses(work / 'test.jed')
                maps.append(bits)
                assert len(bits) == 2226
                assert bits[2192:2194] == {'registered': [0, 1], 'complex': [1, 1], 'simple': [1, 0]}[mode]
                assert bits[2056:2120] == [int(v) for c in b'HDTEST12' for v in f'{c:08b}']
                assert bits[2128:2192] == [1] * 64
                if kind == 'hardware':
                    pins = [PLCC[p - 1] for p in OUTPUTS] if name.endswith('lcc') else OUTPUTS
                    check_plot((work / 'test.doc').read_text(), bits, pins)
                if vectors and simulate:
                    si = work / 'test.si'
                    si.write_text(f'ORDER:{order};\nVECTORS:\n' + vectors)
                    run('csim', ['-l', '-u', library, 'test'], work)
                    if kind == 'hardware':
                        wrong = vectors.splitlines()
                        wrong[-1] = wrong[-1][:-1] + ('L' if wrong[-1][-1] == 'H' else 'H')
                        si.write_text(f'ORDER:{order};\nVECTORS:\n' + '\n'.join(wrong) + '\n')
                        assert 'user expected' in run('csim', ['-l', '-u', library, 'test'], work, 1)
            assert maps[0] == maps[1], (name, label, [i for i, (a, b) in enumerate(zip(*maps)) if a != b])
            cases += 1
            return maps[0]

        for name, h in descriptions.items():
            loaded = root / 'loaded.image'
            run('devlib_read_test', [libraries['hardware'], name, loaded], root)
            assert loaded.read_bytes() == generated[name], (name, 'reader changed modeled image')
            p = lambda pin: PLCC[pin - 1] if name.endswith('lcc') else pin
            modes = ('registered', 'complex', 'simple') if h['mode'] == 'automatic' else (h['mode'],)
            for mode in modes:
                for index, pin in enumerate(OUTPUTS):
                    for inverted in (False, True):
                        q = '!q' if inverted else 'q'
                        for kind in ('d', 't') if mode == 'registered' else ('none',):
                            body = f'pin {p(2)}=a; pin {p(pin)}={q}; '
                            if mode == 'registered':
                                body += f'pin {p(1)}=clk; pin {p(10)}=disable; q.{kind}=a;'
                                order = f'clk,a,disable,{q}'
                                state, vectors = 1, ''
                                for ck, a, disable in [('0', 0, 0), ('C', 1, 0), ('0', 0, 0),
                                                        ('C', 0, 1), ('0', 1, 0), ('C', 1, 0)]:
                                    if ck == 'C':
                                        # Polarity precedes the register;
                                        # its physical output is inverted Q.
                                        state = (a ^ inverted) if kind == 'd' else state ^ (1 ^ a ^ inverted)
                                    vectors += ck + str(a) + str(disable) + ('Z' if disable else 'LH'[state]) + '\n'
                            else:
                                body += 'q=a;'
                                order, vectors = f'a,{q}', f'0{"LH"[inverted]}\n1{"LH"[not inverted]}\n'
                                if mode == 'complex':
                                    body += f'pin {p(3)}=enable; q.oe=enable;'
                                    order = f'a,enable,{q}'
                                    vectors = f'01{"LH"[inverted]}\n11{"LH"[not inverted]}\n10Z\n'
                            bits = check(name, f'{mode}-{pin}-{inverted}-{kind}', body, mode, order, vectors)
                            assert bits[2048 + index] == int(not inverted)
                            assert bits[2120 + index] == int(mode == 'complex')
                            if mode == 'registered':
                                assert bits[2218 + index] == int(kind == 'd')
                # Verify pad inputs and every available feedback route. In
                # simple mode the center outputs have no array feedback.
                if h['mode'] == 'automatic':
                    continue
                for pin in COLUMNS[mode]:
                    other = 22 if pin == 23 else 23
                    prefix = f'pin {p(pin)}=a; pin {p(other)}=q; '
                    body = prefix + 'q=a;'
                    if mode != 'simple':
                        body += "q.oe='b'1;"
                    check(name, f'{mode}-input-{pin}', body, mode, 'a,q', '0L\n1H\n0L\n')
                    # Latched inputs use the bank selected by the actual
                    # column route, not by the destination output pin.
                    if pin != 4:
                        body = prefix + f'pin {p(4)}=le; q=a.lq;'
                        if mode != 'simple':
                            body += "q.oe='b'1;"
                        bits = check(name, f'{mode}-latch-{pin}', body, mode, 'a,le,q',
                                     '01L\n10L\n11H\n00H\n01L\n')
                        column = COLUMNS[mode].index(pin)
                        fuse = 2194 + pin - 2 if pin in range(2, 10) else 2202 + column // 2
                        assert bits[fuse] == 0
                    if pin in OUTPUTS:
                        body = prefix + f'pin {p(2)}=din; a=din; q=a;'
                        if mode != 'simple':
                            body += "a.oe='b'1; q.oe='b'1;"
                        bits = check(name, f'{mode}-feedback-{pin}', body, mode, 'din,a,q', '0LL\n1HH\n0LL\n')
                        if mode == 'simple':
                            assert bits[2120 + OUTPUTS.index(pin)] == 0
                        body = body.replace('q=a;', 'q=a.iol;') + f'pin {p(4)}=le;'
                        bits = check(name, f'{mode}-feedback-latch-{pin}', body, mode,
                                     'din,le,a,q', '01LL\n10HL\n11HH\n00LH\n01LL\n')
                        assert bits[2202 + COLUMNS[mode].index(pin) // 2] == 0
                for pin in set(OUTPUTS) - set(COLUMNS[mode]):
                    work = root / f'{name}-unavailable-feedback-{pin}'
                    work.mkdir()
                    (work / 'test.pld').write_text(
                        f'Name test; Device {name}; pin {p(2)}=a; pin {p(pin)}=q; '
                        f'pin {p(22 if pin == 23 else 23)}=y; q=a; y=q;')
                    run('cupl', ['-jm1', '-u', libraries['hardware'], 'test.pld'], work, 1)
                for index, pin in enumerate(OUTPUTS):
                    for value in (0, 1):
                        body = f"pin {p(2)}=a; pin {p(pin)}=q; q=a; q.tec='b'{value};"
                        if mode != 'simple':
                            body += "q.oe='b'1;"
                        bits = check(name, f'{mode}-buffer-{pin}-{value}', body, mode, simulate=False)
                        assert bits[2210 + index] == value
    print(f'PASS: eight HD interfaces, {cases} native cases and {rejected} rejected descriptions')


if __name__ == '__main__':
    main()
