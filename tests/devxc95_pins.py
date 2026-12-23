#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Hold the pins of the 5 V XC9500 entries to their package roles.

Every package pin of the twelve XC9500 entries with a known pinout is an
I/O pin, ground, supply, a JTAG pin or unconnected. The entries record an
I/O pin as its combinational, registered, .int and .io views; a global
clock, set/reset or output-enable pin adds a clock_input view. Ground,
supply and unconnected pins have one view of that role, and the four JTAG
pins are recorded as ground. xc95180pq160 and xc95180hq208 are not checked.

The archival records of 33 pins disagree with their packages; the generated
images correct them. Each corrected pin takes the records of a pin of its
role in the same entry, and restore() gives the archival image back.
The headers of the ten entries of the XC95108 and larger count the
device's macrocells as internal nodes, where the archival headers count
100; restore() gives those back too. The XC9536 and XC9572 entries keep
100, more than their macrocells.
With the compiler directory as argument, the test also compiles designs
on every corrected pin through the generated and the archival records: cupl
rejects a signal on ground or supply and accepts it on an I/O pin. On an
unconnected pin it accepts it too and leaves it to the fitter to reject.
"""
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

GROUND, SUPPLY, NOT_CONNECTED, CLOCK_INPUT = 2, 3, 19, 12
COMBINATIONAL, REGISTERED = 16, 23

# name: (pins, ground, supply, JTAG, unconnected, global I/O pins)
PACKAGES = {
    'xc9536pc44': (44, [10, 23, 31], [21, 32, 41], [15, 16, 17, 30], [],
                   [5, 6, 7, 39, 40, 42]),
    'xc9536vq44': (44, [4, 17, 25], [15, 26, 35], [9, 10, 11, 24], [],
                   [1, 33, 34, 36, 43, 44]),
    'xc9572pc84': (84, [8, 16, 27, 42, 49, 60], [22, 38, 64, 73, 78], [28, 29, 30, 59], [],
                   [9, 10, 12, 74, 76, 77]),
    'xc9572pq100': (100, [2, 23, 33, 46, 64, 71, 77, 86], [7, 28, 40, 53, 59, 90, 100],
                    [47, 49, 50, 85], [4, 9, 21, 26, 36, 45, 48, 75, 82],
                    [1, 5, 6, 24, 25, 29]),
    'xc95108pc84': (84, [8, 16, 27, 42, 49, 60], [22, 38, 64, 73, 78], [28, 29, 30, 59], [],
                    [9, 10, 12, 74, 76, 77]),
    'xc95108pq100': (100, [2, 23, 33, 46, 64, 71, 77, 86], [7, 28, 40, 53, 59, 90, 100],
                     [47, 49, 50, 85], [], [1, 5, 6, 24, 25, 29]),
    'xc95108pq160': (160, [20, 31, 40, 51, 70, 80, 99, 100, 110, 120, 127, 137, 160],
                     [1, 10, 41, 46, 61, 81, 94, 121, 141, 157], [71, 73, 75, 136],
                     [3, 5, 7, 32, 38, 39, 48, 53, 55, 65, 66, 67, 83, 85, 93, 109, 118, 119,
                      125, 130, 131, 132, 149, 150, 151],
                     [6, 8, 33, 35, 42, 159]),
    'xc95144pq100': (100, [2, 23, 33, 46, 64, 71, 77, 86], [7, 28, 40, 53, 59, 90, 100],
                     [47, 49, 50, 85], [], [1, 3, 4, 5, 6, 24, 25, 29]),
    'xc95144pq160': (160, [20, 31, 40, 51, 70, 80, 99, 100, 110, 120, 127, 137, 160],
                     [1, 10, 41, 46, 61, 81, 94, 121, 141, 157], [71, 73, 75, 136], [],
                     [2, 4, 6, 8, 33, 35, 42, 159]),
    'xc95216pq160': (160, [20, 31, 40, 51, 70, 80, 99, 100, 110, 120, 127, 137, 160],
                     [1, 10, 41, 46, 61, 81, 94, 121, 141, 157], [71, 73, 75, 136], [],
                     [2, 4, 6, 8, 33, 35, 42, 159]),
    'xc95216hq208': (208, [2, 13, 24, 27, 42, 52, 66, 68, 69, 81, 93, 104, 108, 129, 130, 141,
                           156, 163, 177, 190, 207],
                     [1, 11, 26, 53, 59, 65, 79, 92, 105, 124, 132, 153, 157, 172, 181, 184, 204],
                     [94, 96, 98, 176], [], [3, 5, 7, 9, 44, 46, 55, 206]),
    'xc95288hq208': (208, [2, 13, 24, 27, 42, 52, 68, 81, 93, 104, 108, 129, 130, 141, 156,
                           163, 177, 190, 207],
                     [1, 11, 26, 53, 59, 65, 79, 92, 105, 124, 132, 153, 157, 172, 181, 184, 204],
                     [94, 96, 98, 176], [], [3, 5, 7, 9, 44, 46, 55, 206]),
}

# Corrected pins: name: {pin: (pin with the generated records, pin with the
# archival records)}, both in the same entry. Pin 0 is unconnected.
CORRECTED = {
    'xc9536pc44': {39: (5, 38), 40: (5, 38), 42: (5, 38)},
    'xc9536vq44': {26: (15, 25), 33: (43, 32), 34: (43, 32), 36: (43, 32)},
    'xc9572pq100': {3: (10, 1), 8: (10, 1), 4: (0, 2), 9: (0, 2), 21: (0, 2), 26: (0, 2),
                    36: (0, 2), 45: (0, 2), 48: (0, 2), 75: (0, 2), 82: (0, 2)},
    'xc95108pq160': {3: (5, 20), 67: (65, 70)},
    'xc95144pq160': {2: (6, 3), 4: (6, 3), 38: (37, 0), 39: (37, 0)},
    'xc95216pq160': {46: (41, 45)},
    'xc95216hq208': {13: (2, 0), 66: (68, 67), 69: (68, 70), 105: (1, 104), 134: (133, 130)},
    'xc95288hq208': {13: (2, 0), 105: (1, 104), 134: (133, 130)},
}

FAMILIES = ['xc9536', 'xc9572', 'xc95108', 'xc95144', 'xc95216', 'xc95288']

# Internal nodes in the header: the device's macrocells in these entries,
# 100 in the archival images and in the other 5 V entries.
MACROCELLS = {'xc95108pc84': 108, 'xc95108pq100': 108, 'xc95108pq160': 108,
              'xc95144pq100': 144, 'xc95144pq160': 144,
              'xc95180pq160': 180, 'xc95180hq208': 180,
              'xc95216pq160': 216, 'xc95216hq208': 216, 'xc95288hq208': 288}
ARCHIVAL_NODES = 100
NODES = 12          # header offset of the 16-bit internal-node count
# Entries whose generated image differs from the archival one.
RESTORED = set(CORRECTED) | set(MACROCELLS)


def pin_rows(rows, pin):
    """The positions of the records of a pin; they follow each other."""
    found = [n for n, row in enumerate(rows) if struct.unpack_from('<H', row, 2)[0] == pin]
    assert found and found == list(range(found[0], found[-1] + 1)), pin
    assert all(struct.unpack_from('<H', rows[n])[0] == pin for n in found), pin
    return found


def renumbered(rows, source, pin):
    """The records of pin source, given to pin."""
    out = []
    for n in pin_rows(rows, source):
        row = bytearray(rows[n])
        struct.pack_into('<HH', row, 0, pin, pin)
        out.append(row)
    return out


def replace_pins(image, pins):
    """Give every pin the records of another pin of the same image."""
    records = catalog.records(image)
    rows = records[6]
    new = {pin: renumbered(rows, source, pin) for pin, source in pins.items()}
    for pin in sorted(pins, reverse=True):
        found = pin_rows(rows, pin)
        rows[found[0]:found[-1] + 1] = new[pin]
    return binary.image(records)


def internal_nodes(image):
    return struct.unpack_from('<H', catalog.records(image)[3][0], NODES)[0]


def restore(name, image):
    """The archival pin records and header of an entry."""
    if name in CORRECTED:
        image = replace_pins(image, {pin: was for pin, (_, was) in CORRECTED[name].items()})
    if name in MACROCELLS:
        records = catalog.records(image)
        assert struct.unpack_from('<H', records[3][0], NODES)[0] == MACROCELLS[name], name
        struct.pack_into('<H', records[3][0], NODES, ARCHIVAL_NODES)
        image = binary.image(records)
    return image


def roles(image):
    """The role of every package pin, from its records."""
    records = catalog.records(image)
    count = records[3][0][8]
    kinds = {}
    for row in records[6]:
        pin = struct.unpack_from('<H', row, 2)[0]
        if 1 <= pin <= count:
            kinds.setdefault(pin, set()).add(row[5])
    result = {}
    for pin in range(1, count + 1):
        k = kinds.get(pin, set())
        if k == {COMBINATIONAL, REGISTERED}:
            result[pin] = 'io'
        elif k == {COMBINATIONAL, REGISTERED, CLOCK_INPUT}:
            result[pin] = 'global'
        elif k in ({GROUND}, {SUPPLY}, {NOT_CONNECTED}):
            result[pin] = {GROUND: 'ground', SUPPLY: 'supply', NOT_CONNECTED: 'nc'}[k.pop()]
        else:
            result[pin] = repr(sorted(k))
    return result


def expected(name):
    count, ground, supply, jtag, nc, special = PACKAGES[name]
    result = {pin: 'io' for pin in range(1, count + 1)}
    for role, pins in (('ground', ground + jtag), ('supply', supply), ('nc', nc),
                       ('global', special)):
        for pin in pins:
            assert result[pin] == 'io', (name, pin)
            result[pin] = role
    return result


def images():
    """Generated and archival images of the checked entries."""
    generated, archival = {}, {}
    for family in FAMILIES:
        path = ROOT / 'devices/fitters' / (family + '.dev')
        for entry in catalog.entries(devcompile.compile_text(path.read_text(), str(path))):
            if entry['name'] in PACKAGES:
                generated[entry['name']] = entry
    for name in PACKAGES:
        path = ROOT / 'devices/cupl' / (name + '.dev')
        archival[name] = catalog.entries(devcompile.compile_text(path.read_text(), str(path)))[0]
    assert set(generated) == set(PACKAGES), set(PACKAGES) - set(generated)
    return generated, archival


def check_records(generated, archival):
    """The roles and the corrected records of every checked entry."""
    corrected = 0
    for name in PACKAGES:
        new, old = generated[name]['image'], archival[name]['image']
        want = expected(name)
        got = roles(new)
        assert got == want, (name, {p: (got[p], want[p]) for p in want if got[p] != want[p]})
        # The archival records disagree with the package exactly on the
        # corrected pins.
        before = roles(old)
        assert {p for p in want if before[p] != want[p]} == set(CORRECTED.get(name, {})), name
        # The header counts the macrocells as internal nodes, at least 100.
        assert internal_nodes(new) == MACROCELLS.get(name, ARCHIVAL_NODES), name
        assert internal_nodes(old) == ARCHIVAL_NODES, name
        rows = catalog.records(new)[6]
        for pin, (now, was) in CORRECTED.get(name, {}).items():
            assert want[pin] == (want[now] if now else 'nc'), (name, pin)
            assert before[pin] == (want[was] if was else 'nc'), (name, pin)
            assert [rows[n] for n in pin_rows(rows, pin)] == renumbered(rows, now, pin), (name, pin)
            corrected += 1
        if name not in RESTORED:
            assert new == old, name
            continue
        # Apart from the corrected pins and header, and the node lines past
        # 255 that devfitters audits, the generated image is the archival image.
        a, b = catalog.records(restore(name, new)), catalog.records(old)
        assert [n for n, (x, y) in enumerate(zip(a, b)) if x != y] in ([], [6]), name
        tail = [row for row in a[6] if struct.unpack_from('<H', row, 2)[0] > 255]
        assert a[6][:len(a[6]) - len(tail)] == b[6], name
    return corrected


def compile_design(exe, library, device, source, root, label):
    work = root / label
    work.mkdir()
    (work / 'test.pld').write_text(f'Name test; Device {device}; {source}\n')
    env = dict(os.environ, FUSECRAFT_SHARE=str(exe.parent.parent / 'share/fusecraft'))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    proc = subprocess.run([str(exe), '-bam1', '-u', str(library), 'test.pld'], cwd=work,
                          env=env, capture_output=True, text=True, timeout=30)
    return proc.returncode == 0, proc.stdout + proc.stderr


def check_compiler(bindir, generated, archival):
    """cupl rejects a signal on ground or supply and accepts it elsewhere."""
    exe = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')
    cases = 0
    with tempfile.TemporaryDirectory(prefix='devxc95-') as temp:
        root = Path(temp)
        new, old = root / 'new.dl', root / 'old.dl'
        new.write_bytes(catalog.pack_library([generated[n] for n in CORRECTED]))
        old.write_bytes(catalog.pack_library([archival[n] for n in CORRECTED]))
        for name, pins in CORRECTED.items():
            want, before = expected(name), roles(archival[name]['image'])
            plain = [p for p in want if want[p] == 'io' and p not in pins]
            a, b, c = plain[:3]
            for pin in pins:
                for role, source in (
                        ('input', f'pin {pin} = x; pin {a} = c; pin {b} = y; y = x & c;'),
                        ('output', f'pin {a} = x; pin {b} = c; pin {pin} = y; y = x & c;'),
                        ('register', f'pin {a} = x; pin {b} = k; pin {pin} = y; y.d = x; y.ck = k;'),
                        ('feedback', f'pin {a} = x; pin {pin} = y; pin {c} = z; y = x; z = y.io & x;')):
                    for label, library, roles_ in (('new', new, want), ('old', old, before)):
                        ok, text = compile_design(exe, library, name, source, root,
                                                  f'{name}-{pin}-{role}-{label}')
                        # cupl binds a signal on an unconnected pin to
                        # record zero; the fitter rejects it.
                        usable = roles_[pin] in ('io', 'global', 'nc')
                        assert ok == usable, (name, pin, role, label, text)
                        cases += 1
    return cases


def main():
    bindir = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else None
    generated, archival = images()
    corrected = check_records(generated, archival)
    assert corrected == sum(len(p) for p in CORRECTED.values()) == 33
    cases = check_compiler(bindir, generated, archival) if bindir else 0
    print(f'PASS: {len(PACKAGES)} XC9500 entries, {corrected} corrected pins, '
          f'{cases} compiled designs')


if __name__ == '__main__':
    main()
