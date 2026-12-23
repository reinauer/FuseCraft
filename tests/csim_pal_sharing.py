#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""SP/RSP catalog maps with independently assembled product and route bits."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_fixed_pal import geometry as pin_geometry


def geometry(size, registers, package):
    columns, outputs, clock, enable, pins, registered = pin_geometry(size, registers, package)
    width = size * 2
    routes, data, enables = {}, {}, {}
    first = width * 64 + 8
    for pair in range(4):
        left = pair * 2
        terms = list(range(pair * 16, pair * 16 + 16))
        if left not in registered:
            enables[left] = terms.pop(0)
        if left + 1 not in registered:
            enables[left + 1] = terms.pop()
        data[left] = data[left + 1] = terms
        for term in terms:
            routes[term] = (first, left)
            first += 2
    return columns, outputs, clock, enable, pins, registered, width, routes, data, enables, first


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal-sharing-') as tmp:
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

        for size, registers in itertools.product((16, 20), (0, 4, 6, 8)):
            for package in (('',) if size == 16 else ('', 'lcc')):
                name = f'p{size}' + (f'rsp{registers}' if registers else 'sp8') + package
                columns, outputs, clock, enable, pins, registered, width, routes, data, enables, count = geometry(size, registers, package)
                work = root / name
                work.mkdir()

                def row(bits, term, *literals):
                    bits[width * term:width * (term + 1)] = [1] * width
                    for literal in literals:
                        bits[width * term + literal] = 0

                def route(bits, term, mask, *literals):
                    row(bits, term, *literals)
                    first, _ = routes[term]
                    bits[first:first + 2] = [int(not (mask & 1)), int(not (mask & 2))]

                def blank(polarity=0):
                    bits = [0] * count
                    bits[width * 64:width * 64 + 8] = [polarity] * 8
                    for term in enables.values():
                        row(bits, term)
                    return bits

                def write_map(bits, file='test.jed', heading=True, qp=None):
                    title = f'Device {name}\n' if heading else 'raw\n'
                    (work / file).write_text(f'\x02{title}*QF{len(bits)}*QP{pins if qp is None else qp}*L0 ' +
                                             ''.join(map(str, bits)) + '*\x030000\n')

                order = ['P' + str(p) for p in (([clock, enable] if registers else []) + [columns[0], *outputs])]
                # Every shared row, routed left, right, both, or nowhere.
                # RSP6 includes pairs with one register and one pad cell.
                for term, (_, left) in routes.items():
                    for mask in range(4):
                        inverse = term % 2
                        bits = blank()
                        polarity = [(term + i) % 2 for i in range(8)]
                        bits[width * 64:width * 64 + 8] = polarity
                        route(bits, term, mask, inverse)
                        write_map(bits)
                        state, vectors = [0] * 8, []
                        for clk, a, oe in [('C', 0, 0), ('0', 1, 0), ('C', 1, 0),
                                           ('C', 0, 1), ('0', 1, 0), ('C', 1, 0)]:
                            sums = [0] * 8
                            for i in range(2):
                                if mask & (1 << i):
                                    sums[left + i] = a ^ inverse
                            if clk == 'C':
                                state = [sums[i] ^ polarity[i] for i in range(8)]
                            shown = ''.join('Z' if i in registered and oe else
                                            'LH'[1 ^ (state[i] if i in registered else sums[i] ^ polarity[i])]
                                            for i in range(8))
                            vectors.append((f'{clk}{oe}' if registers else '') + str(a) + shown)
                        simulate(work, name, order, vectors)

                # All dedicated inputs and both literal polarities.
                for pair, pin in enumerate(columns):
                    if pin in outputs:
                        continue
                    for inverse in (0, 1):
                        bits = blank(1)
                        for left in range(0, 8, 2):
                            route(bits, data[left][0], 3, 2 * pair + inverse)
                        write_map(bits)
                        simulate(work, name, ['P' + str(p) for p in
                                 (([clock, enable] if registers else []) + [pin, *outputs])],
                                 [('C0' if registers else '') + str(a) + 'LH'[a ^ inverse] * 8 for a in (0, 1, 0)])

                for mc, term in enables.items():
                    bits = blank(1)
                    route(bits, data[mc][0], 1 << (mc % 2))
                    row(bits, term, 0)
                    write_map(bits)
                    simulate(work, name, ['P' + str(p) for p in (columns[0], outputs[mc])],
                             ['0Z', '1H', '0Z', '1H'])
                    if outputs[mc] not in columns:
                        continue
                    neighbour = mc ^ 1
                    bits = blank(1)
                    bits[width * term:width * (term + 1)] = [0] * width
                    route(bits, data[mc][0], 1 << (neighbour % 2), 2 * columns.index(outputs[mc]))
                    write_map(bits)
                    simulate(work, name, ['P' + str(p) for p in
                             (([clock, enable] if registers else []) + [outputs[mc], outputs[neighbour]])],
                             [('C0' if registers else '') + str(a) + 'LH'[a] for a in (0, 1, 0)])

                # Register feedback while outputs are disabled. Initialize
                # through a clock before observing unspecified startup.
                for source in sorted(registered):
                    for polarity in (0, 1):
                        dest = next(i for i in sorted(registered) if i != source)
                        bits = blank(polarity)
                        route(bits, data[source][source % 2], 1 << (source % 2), 0)
                        route(bits, data[dest][dest % 2], 1 << (dest % 2), 2 * columns.index(outputs[source]))
                        write_map(bits)
                        state, vectors = [0] * 8, []
                        for clk, a, oe in [('C', 0, 1), ('C', 1, 1), ('C', 0, 1),
                                           ('0', 1, 0), ('C', 1, 0), ('C', 0, 0)]:
                            sums = [0] * 8
                            sums[source], sums[dest] = a, 1 ^ state[source]
                            if clk == 'C':
                                state = [v ^ polarity for v in sums]
                            vectors.append(f'{clk}{oe}{a}' + ''.join('Z' if oe else 'LH'[1 ^ state[i]]
                                                                                    for i in (source, dest)))
                        simulate(work, name, ['P' + str(p) for p in
                                 (clock, enable, columns[0], outputs[source], outputs[dest])], vectors)

                # Equal sums may share one term, or use separate rows.
                # The two maps must have the same circuit, including when
                # a shared row drives a combinational/registered pair.
                left, right = blank(1), blank(1)
                for mc in range(0, 8, 2):
                    route(left, data[mc][0], 3, 0)
                    route(right, data[mc][-1], 1, 0)
                    route(right, data[mc][-2], 2, 0)
                write_map(left, 'left.jed')
                write_map(right, 'right.jed')
                args = []
                if registers:
                    listing = run('jedcompare', ['--list-state', 'left.jed'], work)
                    states = re.findall(r'^(R\d+)=X$', listing, re.M)
                    assert set(states) == {f'R{outputs[i]}' for i in registered}, listing
                    run('jedcompare', ['--sequential', 'left.jed', 'right.jed'], work, 2)
                    preload = ','.join(s + '=init_' + s for s in states)
                    args = ['--sequential', '--preload-left', preload, '--preload-right', preload]
                    zero = ','.join(s + '=0' for s in states)
                    changed = ','.join(s + ('=1' if i == 0 else '=0') for i, s in enumerate(states))
                    run('jedcompare', ['--sequential', '--preload-left', zero,
                        '--preload-right', changed, 'left.jed', 'left.jed'], work, 1)
                proof = run('jedcompare', [*args, 'left.jed', 'right.jed'], work)
                if registers:
                    assert f'{1 << registers} initial assignments' in proof, proof
                route(right, data[0][-2], 2, 1)
                write_map(right, 'right.jed')
                run('jedcompare', [*args, 'left.jed', 'right.jed'], work, 1)

                # Disconnected live terms cannot add an input dependency.
                left, right = blank(1), blank(1)
                route(right, data[0][0], 0, 0)
                write_map(left, 'left.jed')
                write_map(right, 'right.jed')
                run('jedcompare', [*args, 'left.jed', 'right.jed'], work)
                for literals, value in (((), 1), ((0, 1), 0)):
                    bits = blank(1)
                    for mc in range(0, 8, 2):
                        route(bits, data[mc][0], 3, *literals)
                    write_map(bits)
                    simulate(work, name, ['P' + str(p) for p in
                             (([clock, enable] if registers else []) + outputs)],
                             [('C0' if registers else '') + 'LH'[value] * 8])

                for low, inverse in itertools.product((0, 1), (0, 1)):
                    source = f'Name test;Device {name};pin {columns[0]}=a;'
                    if registers:
                        source += f'pin {clock}=clk;pin {enable}=oe;'
                    for mc in range(8):
                        source += f'pin {outputs[mc]}={"!" if low else ""}q{mc};'
                        source += f'q{mc}{".d" if mc in registered else ""}={"!" if inverse else ""}a;'
                    (work / 'test.pld').write_text(source)
                    run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
                    for flags in ('-l', '-fl'):
                        simulate(work, name, (['clk', 'oe'] if registers else []) + ['a'] +
                                 [f'q{i}' for i in range(8)],
                                 [('C0' if registers else '') + str(a) + 'LH'[a ^ inverse] * 8 for a in (0, 1, 0)], flags)
                    (work / 'test.pld').unlink()
                    (work / 'test.abs').unlink()

                bits = blank(1)
                write_map(bits, heading=False)
                assert 'require a device name' in run('csim', ['-fl', 'test'], work, 1)
                if count == 2696:
                    # Without QP this count cannot distinguish RSP8 from
                    # PEEL18CV8 either. A named map must remain accepted.
                    write_map(bits, heading=False, qp=0)
                    assert 'require a device name' in run('csim', ['-fl', 'test'], work, 1)
                    run('jedcompare', ['-d', name, *args, 'test.jed', 'test.jed'], work)
                write_map(bits, qp=pins + 1)
                assert f'QP{pins + 1}' in run('jedcompare', ['-d', name, 'test.jed', 'test.jed'], work, 2)
                write_map(bits[:-1])
                assert 'fuses' in run('csim', ['-fl', name, 'test'], work, 1)

    print(f'PASS: {checks} PAL sharing simulation and equivalence checks')


if __name__ == '__main__':
    main()
