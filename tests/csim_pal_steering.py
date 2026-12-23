#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL20S10/RS routing, cells and packages from independent raw maps."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC, DIP24_TO_MLCC


# AMD PAL Device Data Book (1988), pages 5-103 through 5-112.
# The four middle pairs share 14 combinational or 16 registered terms.
# The two end cells have fixed sums; combinational cells use edge rows
# for OE. Polarity precedes D, with fixed Q-bar output and feedback.
def geometry(registers, package):
    registered = set(range((10 - registers) // 2, (10 + registers) // 2))
    columns = [p for pair in zip(range(2, 12), range(23, 13, -1)) for p in pair]
    if not registers:
        columns[1], columns[-1] = 1, 13
    outputs = list(range(23, 13, -1))
    clock, enable, pins = 1, 13, 24
    if package:
        mapping = DIP24_TO_LCC if package == 'lcc' else DIP24_TO_MLCC
        columns = [mapping[p] for p in columns]
        outputs = [mapping[p] for p in outputs]
        clock, enable, pins = mapping[clock], mapping[enable], 28
    data, enables, routes = {}, {}, {}
    for mc, first in ((0, 0), (9, 72)):
        data[mc] = list(range(first, first + 8))
        if mc not in registered:
            enables[mc] = data[mc].pop(0 if mc == 0 else -1)
    fuse = 3210
    for pair in range(4):
        left, first = 1 + 2 * pair, 8 + 16 * pair
        terms = list(range(first, first + 16))
        if left not in registered:
            enables[left], enables[left + 1] = terms.pop(0), terms.pop()
        for term in terms:
            routes[term] = (fuse, left)
            fuse += 2
        data[left] = data[left + 1] = terms
    return columns, outputs, clock, enable, pins, registered, data, enables, routes, fuse


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal-steering-') as tmp:
        root = Path(tmp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(work, name, order, vectors, flags='-fl', negative=True, directives=''):
            header = directives + 'ORDER:' + ','.join(map(str, order)) + ';\nVECTORS:\n'
            si = work / 'test.si'
            si.write_text(header + '\n'.join(vectors) + '\n')
            text = run('csim', [flags, '-u', library, name, 'test'], work)
            assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors), text
            if negative:
                wrong = vectors.copy()
                assert wrong[-1][-1] in 'LH'
                wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
                si.write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', [flags, '-u', library, name, 'test'], work, 1)
            return text

        for registers, package in itertools.product((0, 4, 8, 10), ('', 'lcc', 'mlcc')):
            name = ('p20s10' if not registers else f'p20rs{registers}') + package
            columns, outputs, clock, enable, pins, registered, data, enables, routes, count = geometry(registers, package)
            work = root / name
            work.mkdir()

            def row(bits, term, *literals):
                bits[40 * term:40 * (term + 1)] = [1] * 40
                for literal in literals:
                    bits[40 * term + literal] = 0

            def route(bits, mc, term, *literals):
                row(bits, term, *literals)
                if term in routes:
                    first, left = routes[term]
                    bits[first:first + 2] = [1, 1]
                    bits[first + mc - left] = 0

            def blank(polarity=0):
                # Retain the longer RS4 MLCC catalog form as well as
                # testing the 3330-bit form below.
                bits = [0] * (3338 if name == 'p20rs4mlcc' else count)
                bits[3200:3210] = [polarity] * 10
                for term in enables.values():
                    row(bits, term)
                return bits

            def write_map(bits, file='test.jed', heading=True, qp=None):
                title = f'Device {name}\n' if heading else 'raw\n'
                (work / file).write_text(f'\x02{title}*QF{len(bits)}*QP{pins if qp is None else qp}*L0 ' +
                                         ''.join(map(str, bits)) + '*\x030000\n')

            order = ([clock, enable] if registers else []) + [columns[0], *outputs]
            order = ['P' + str(p) for p in order]
            # Every physical data row, both possible destinations, both
            # output polarities and both polarities of the input literal.
            for mc in range(10):
                for term in data[mc]:
                    inverse = term % 2
                    bits = blank()
                    polarity = [(term + i) % 2 for i in range(10)]
                    bits[3200:3210] = polarity
                    route(bits, mc, term, inverse)
                    write_map(bits)
                    vectors = []
                    state = [0] * 10
                    for clk, a, oe in [('0', 0, 0), ('C', 0, 0), ('0', 1, 0),
                                       ('C', 1, 0), ('C', 0, 1), ('0', 1, 0)]:
                        sums = [0] * 10
                        sums[mc] = a ^ inverse
                        if clk == 'C':
                            state = [sums[i] ^ polarity[i] for i in range(10)]
                        shown = ''.join('Z' if i in registered and oe else
                                        'LH'[1 ^ (state[i] if i in registered else sums[i] ^ polarity[i])]
                                        for i in range(10))
                        vectors.append((f'{clk}{oe}' if registers else '') + str(a) + shown)
                    simulate(work, name, order, vectors)

            # Every dedicated input pair, including S10 clock/OE pins.
            for pair, pin in enumerate(columns):
                if pin in outputs:
                    continue
                for inverse in (0, 1):
                    bits = blank(1)
                    for mc in range(10):
                        route(bits, mc, data[mc][mc % 2], pair * 2 + inverse)
                    write_map(bits)
                    values = [('C0' if registers else '') + str(a) + 'LH'[a ^ inverse] * 10
                              for a in (0, 1, 0)]
                    simulate(work, name, ['P' + str(p) for p in
                             (([clock, enable] if registers else []) + [pin, *outputs])], values)

            # Conditional OE at every combinational cell, including both
            # sides of a shared group. A disabled pad remains an input.
            for mc, term in enables.items():
                bits = blank(1)
                route(bits, mc, data[mc][0])
                row(bits, term, 0)
                write_map(bits)
                simulate(work, name, ['P' + str(p) for p in (columns[0], outputs[mc])],
                         ['0Z', '1H', '0Z', '1H'])
                if outputs[mc] not in columns:
                    continue
                dest = (mc + 1) % 10
                bits = blank(1)
                bits[term * 40:(term + 1) * 40] = [0] * 40
                # Live terms routed only to the neighbour must not turn
                # this disconnected, disabled sum into an output.
                if data[mc][0] in routes:
                    first, left = routes[data[mc][0]]
                    neighbour = left + (mc == left)
                    route(bits, neighbour, data[mc][0], 2 * columns.index(outputs[mc]))
                route(bits, dest, data[dest][-1], 2 * columns.index(outputs[mc]))
                write_map(bits)
                simulate(work, name, ['P' + str(p) for p in
                         (([clock, enable] if registers else []) + [outputs[mc], outputs[dest]])],
                         [('C0' if registers else '') + str(a) + 'LH'[a] for a in (0, 1, 0)])

            # Register feedback is Q-bar, remains live with OE high, and
            # starts high even when the polarity bit is programmed.
            for source in sorted(registered):
                for polarity in (0, 1):
                    dest = (source + 1) % 10
                    if dest not in registered:
                        dest = (source - 1) % 10
                    bits = blank(polarity)
                    route(bits, source, data[source][source % 2], 0)
                    route(bits, dest, data[dest][dest % 2], 2 * columns.index(outputs[source]))
                    write_map(bits)
                    state = [0] * 10
                    vectors = []
                    for clk, a, oe in [('0', 0, 0), ('C', 1, 1), ('C', 0, 1),
                                       ('0', 1, 0), ('C', 1, 0), ('C', 0, 0)]:
                        sums = [0] * 10
                        sums[source], sums[dest] = a, 1 ^ state[source]
                        if clk == 'C':
                            state = [x ^ polarity for x in sums]
                        vectors.append(f'{clk}{oe}{a}' + ''.join('Z' if oe else 'LH'[1 ^ state[i]]
                                                                                for i in (source, dest)))
                    simulate(work, name, ['P' + str(p) for p in
                             (clock, enable, columns[0], outputs[source], outputs[dest])], vectors)

            # Empty and contradictory products; a disconnected live row
            # must neither drive an output nor add spurious proof inputs.
            for literals, value in (((), 1), ((0, 1), 0)):
                bits = blank(1)
                for mc in range(10):
                    route(bits, mc, data[mc][mc % 2], *literals)
                write_map(bits)
                simulate(work, name, ['P' + str(p) for p in
                         (([clock, enable] if registers else []) + outputs)],
                         [('C0' if registers else '') + 'LH'[value] * 10])
            bits = blank(1)
            write_map(bits, 'left.jed')
            term = data[1][0]
            row(bits, term, 0)
            first, _ = routes[term]
            bits[first:first + 2] = [1, 1]
            write_map(bits, 'right.jed')
            args = ['--sequential'] if registers else []
            run('jedcompare', [*args, 'left.jed', 'right.jed'], work)
            bits[first:first + 2] = [0, 0]
            write_map(bits)
            text = run('csim', ['-fl', name, 'test'], work, 1)
            assert 'steered to both outputs' in text, text
            run('jedcompare', [*args, 'test.jed', 'test.jed'], work, 2)

            # A synthetic empty-sum row must not steal the first fault
            # address of the next physical steering group.
            if registers >= 8:
                bits = blank(1)
                route(bits, 3, 24, 0)
                write_map(bits)
                simulate(work, name, order, ['C00LLLHLLLLLL'], directives='STUCKH 960;\n')

            # Permuting shared rows preserves behavior; changing just the
            # destination yields a pin-level counterexample.
            left, right = blank(1), blank(1)
            for mc in range(10):
                route(left, mc, data[mc][mc % 2], 0)
                route(right, mc, data[mc][-1 - mc % 2], 0)
            write_map(left, 'left.jed')
            write_map(right, 'right.jed')
            run('jedcompare', [*args, 'left.jed', 'right.jed'], work)
            first, _ = routes[data[1][-2]]
            right[first:first + 2] = [1, 0]
            write_map(right, 'right.jed')
            # The other output already computes A; removing A from this
            # output is still observable after the first clock.
            run('jedcompare', [*args, 'left.jed', 'right.jed'], work, 1)
            if registers:
                listing = run('jedcompare', ['--list-state', 'left.jed'], work)
                states = re.findall(r'^(R\d+)=0$', listing, re.M)
                assert set(states) == {f'R{outputs[i]}' for i in registered}, listing
                preload = ','.join(s + '=s' for s in states)
                run('jedcompare', ['--sequential', '--preload-left', preload,
                    '--preload-right', preload, 'left.jed', 'left.jed'], work)
                run('jedcompare', ['--sequential', '--preload-left', states[0] + '=0',
                    '--preload-right', states[0] + '=1', 'left.jed', 'left.jed'], work, 1)

            # Compiler and raw-map paths agree after the first clock for
            # both polarities of every cell, including shared sum pairs.
            for mc, low, inverse in itertools.product(range(10), (0, 1), (0, 1)):
                source = (f'Name test;Device {name};pin {columns[0]}=a;'
                          f'pin {outputs[mc]}={"!" if low else ""}q;')
                if registers:
                    source += f'pin {clock}=clk;pin {enable}=oe;'
                source += f'q{".d" if mc in registered else ""}={"!" if inverse else ""}a;'
                (work / 'test.pld').write_text(source)
                run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
                values = [('C0' if registers else '') + str(a) + 'LH'[a ^ inverse] for a in (0, 1, 0)]
                for flags in ('-l', '-fl'):
                    simulate(work, name, (['clk', 'oe'] if registers else []) + ['a', 'q'], values, flags)
                (work / 'test.pld').unlink()
                (work / 'test.abs').unlink()

            # Identical equations on both sides still need distinct
            # physical terms: the compiler must not connect one to both.
            source = f'Name test;Device {name};pin {columns[0]}=a;'
            if registers:
                source += f'pin {clock}=clk;pin {enable}=oe;'
            for mc in range(10):
                source += f'pin {outputs[mc]}=q{mc};'
                source += f'q{mc}{".d" if mc in registered else ""}=a;'
            (work / 'test.pld').write_text(source)
            run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
            for flags in ('-l', '-fl'):
                simulate(work, name, (['clk', 'oe'] if registers else []) +
                         ['a'] + [f'q{i}' for i in range(10)],
                         [('C0' if registers else '') + str(a) + 'LH'[a] * 10 for a in (0, 1, 0)], flags)
            (work / 'test.pld').unlink()
            (work / 'test.abs').unlink()

            bits = blank(1)
            write_map(bits, heading=False)
            assert 'require a device name' in run('csim', ['-fl', 'test'], work, 1)
            write_map(bits, qp=pins + 1)
            assert f'QP{pins + 1}' in run('jedcompare', ['-d', name, 'test.jed', 'test.jed'], work, 2)
            write_map(bits[:-1])
            assert 'fuses' in run('csim', ['-fl', name, 'test'], work, 1)
            if name == 'p20rs4mlcc':
                write_map(bits[:3330], 'right.jed')
                bits[3330:] = [1] * 8
                write_map(bits, 'left.jed')
                run('jedcompare', ['--sequential', 'left.jed', 'right.jed'], work)

    print(f'PASS: {checks} PAL steering simulation and equivalence checks')


if __name__ == '__main__':
    main()
