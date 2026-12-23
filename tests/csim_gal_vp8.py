#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""GAL VP8 mode, routing and output-buffer tests from independent fuse maps."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC
from defects import fuses


# Lattice GAL16VP8/GAL20VP8 data sheets, pages4 through9. VP8 packages
# move the supplies to the package center; these are physical pin maps.
def geometry(size, mode, package):
    if size == 16:
        outputs = [19, 18, 17, 16, 14, 13, 12, 11]
        columns = {
            's': [20, 1, 2, 19, 3, 18, 4, 17, 6, 13, 7, 12, 8, 11, 9, 10],
            'ma': [20, 1, 2, 18, 3, 17, 4, 16, 6, 14, 7, 13, 8, 12, 9, 10],
            'ms': [20, 19, 2, 18, 3, 17, 4, 16, 6, 14, 7, 13, 8, 12, 9, 11],
        }[mode]
        clock, enable, pins = 1, 10, 20
    else:
        outputs = [22, 21, 20, 19, 17, 16, 15, 14]
        columns = {
            's': [24, 1, 2, 23, 3, 22, 4, 21, 5, 20, 7, 16, 8, 15, 9, 14, 10, 13, 11, 12],
            'ma': [24, 1, 2, 23, 3, 21, 4, 20, 5, 19, 7, 17, 8, 16, 9, 15, 10, 13, 11, 12],
            'ms': [24, 23, 2, 22, 3, 21, 4, 20, 5, 19, 7, 17, 8, 16, 9, 15, 10, 14, 11, 13],
        }[mode]
        clock, enable, pins = 1, 12, 24
    if package:
        columns = [DIP24_TO_LCC[p] for p in columns]
        outputs = [DIP24_TO_LCC[p] for p in outputs]
        clock, enable, pins = DIP24_TO_LCC[clock], DIP24_TO_LCC[enable], 28
    return columns, outputs, clock, enable, pins


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='gal-vp8-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for size, package in ((16, ''), (20, ''), (20, 'lcc')):
            width, plane = 2*size, 128*size
            polarity, ac1, ptd, syn, ac0, ac2 = (plane+i for i in (0, 72, 80, 144, 145, 146))
            for mode in ('s', 'ma', 'ms'):
                name = f'g{size}vp8{mode}{package}'
                automatic = f'g{size}vp8{package}'
                work = root / name
                work.mkdir()
                columns, outputs, clock, enable, pins = geometry(size, mode, package)
                registered = mode == 'ms'
                first_data = 1 if mode == 'ma' else 0

                def row(bits, term, *literals):
                    bits[term*width:(term+1)*width] = [1]*width
                    for literal in literals:
                        bits[term*width+literal] = 0

                def blank():
                    bits = [0]*(plane+154)
                    bits[polarity:polarity+8] = [1]*8
                    bits[ac1:ac1+8] = [int(mode == 'ma')]*8
                    bits[ptd:ptd+64] = [1]*64
                    bits[syn], bits[ac0] = int(mode != 'ms'), int(mode != 's')
                    bits[ac2:ac2+8] = [1]*8
                    if mode == 'ma':
                        for mc in range(8):
                            row(bits, mc*8)
                    return bits

                def write(bits, filename='test.jed', heading=name, qp=None):
                    (work / filename).write_text(f'\x02{heading}\n*QF{len(bits)}*QP{pins if qp is None else qp}*L0 '+
                                                 ''.join(map(str, bits))+'*\x030000\n')

                def simulate(order, vectors, flags='-fl', device=name):
                    header = 'ORDER:' + ','.join(order) + ';\nVECTORS:\n'
                    si = work / 'test.si'
                    si.write_text(header+'\n'.join(vectors)+'\n')
                    args = [flags, '-u', library, *([device] if device else []), 'test']
                    text = run('csim', args, work)
                    assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors), text
                    wrong = vectors.copy()
                    wrong[-1] = wrong[-1][:-1]+('H' if wrong[-1][-1] != 'H' else 'L')
                    si.write_text(header+'\n'.join(wrong)+'\n')
                    assert 'user expected' in run('csim', args, work, 1)

                def levels(bits, values):
                    return ''.join('Z' if value and not bits[ac2+i] else 'LH'[value]
                                   for i, value in enumerate(values))

                prefix = [f'P{clock}', f'P{enable}'] if registered else []
                # Every data row and dedicated input literal in all eight
                # cells, with alternating polarity and buffer controls.
                for local, column, inverse in itertools.product(range(first_data, 8), range(size), (0, 1)):
                    pin = columns[column]
                    if pin in outputs:
                        continue
                    bits = blank()
                    for mc in range(8):
                        bits[polarity+mc] = mc%2
                        bits[ac2+mc] = (mc+local)%2
                        row(bits, mc*8+local, 2*column+inverse)
                    write(bits)
                    vectors = [('C0' if registered else '')+str(a)+
                               levels(bits, [a^inverse^(1-bits[polarity+i]) for i in range(8)])
                               for a in (0, 1, 0)]
                    simulate(prefix+[f'P{pin}', *(f'P{p}' for p in outputs)], vectors)

                # All AC2 combinations, and every polarity combination.
                # Register power-up is high before the open-drain buffer,
                # independently of the polarity selector before D.
                for bank in (ac2, polarity):
                    for values in itertools.product((0, 1), repeat=8):
                        bits = blank()
                        bits[bank:bank+8] = values
                        for mc in range(8):
                            row(bits, mc*8+first_data)
                        write(bits)
                        after = levels(bits, bits[polarity:polarity+8])
                        vectors = ['00'+levels(bits, [1]*8), 'C0'+after, '01'+'Z'*8, '00'+after] if registered else [after]
                        simulate(prefix+[f'P{p}' for p in outputs], vectors)

                # Every product-disable bit independently suppresses its
                # row; the OE row in complex mode disables the pad.
                for term in range(64):
                    bits = blank()
                    mc = term//8
                    row(bits, term)
                    if mode == 'ma' and term%8 == 0:
                        row(bits, term+1)
                    bits[ptd+term] = 0
                    write(bits)
                    value = 'Z' if mode == 'ma' and term%8 == 0 else 'L'
                    simulate(prefix+[f'P{outputs[mc]}'], [('C0' if registered else '')+value])

                if mode == 's':
                    # The six feedback-capable cells may independently
                    # become inputs; keep the two dedicated cells driven.
                    selectable = (0, 1, 2, 5, 6, 7)
                    ordered = (*selectable, 3, 4)
                    for values in itertools.product((0, 1), repeat=6):
                        bits = blank()
                        for mc, value in zip(selectable, values):
                            bits[ac1+mc] = value
                        for mc in range(8):
                            row(bits, mc*8)
                        write(bits)
                        vectors = [''.join(str(a) if bits[ac1+mc] else 'H' for mc in ordered) for a in (0, 1)]
                        simulate([f'P{outputs[mc]}' for mc in ordered], vectors)

                if mode == 'ma':
                    # AC1 does not select a different complex-mode circuit.
                    for values in itertools.product((0, 1), repeat=8):
                        bits = blank()
                        bits[ac1:ac1+8] = values
                        for mc in range(8):
                            row(bits, mc*8+1)
                        write(bits)
                        simulate([f'P{p}' for p in outputs], ['H'*8])
                    # Independent OE for every cell, including PTD above.
                    for mc in range(8):
                        bits = blank()
                        row(bits, mc*8, 0)
                        row(bits, mc*8+1)
                        write(bits)
                        simulate([f'P{columns[0]}', f'P{outputs[mc]}'], ['0Z', '1H', '0Z', '1H'])
                if registered:
                    # Mix registered and combinational cells under every
                    # AC1 combination; global OE controls registers only.
                    for values in itertools.product((0, 1), repeat=8):
                        bits = blank()
                        bits[ac1:ac1+8] = values
                        for mc in range(8):
                            row(bits, mc*8, *(() if values[mc] else (0,)))
                            if values[mc]:
                                row(bits, mc*8+1, 0)
                        write(bits)
                        simulate(prefix+[f'P{columns[0]}', *(f'P{p}' for p in outputs)],
                                 ['000'+''.join('L' if v else 'H' for v in values),
                                  'C00'+'L'*8, '001'+''.join('H' if v else 'L' for v in values),
                                  'C01'+'H'*8, '011'+''.join('H' if v else 'Z' for v in values)])

                # Every feedback route, both literals and buffer modes.
                # In registered mode feedback precedes the output buffer
                # and remains valid with global OE disabled.
                for source, inverse, drain in itertools.product(range(8), (0, 1), (0, 1)):
                    if outputs[source] not in columns:
                        continue
                    dest = (source+1)%8
                    bits = blank()
                    bits[ac2+source] = 1-drain
                    row(bits, source*8+first_data, 0)
                    row(bits, dest*8+first_data, 2*columns.index(outputs[source])+inverse)
                    write(bits)
                    if registered:
                        vectors = ['000'+('Z' if drain else 'H')+'H',
                                   'C10ZZ', 'C00L'+'LH'[inverse],
                                   'C01'+('Z' if drain else 'H')+'LH'[inverse],
                                   'C01'+('Z' if drain else 'H')+'LH'[1^inverse]]
                        simulate(prefix+[f'P{columns[0]}', f'P{outputs[source]}', f'P{outputs[dest]}'], vectors)
                    elif not drain:
                        simulate([f'P{columns[0]}', f'P{outputs[source]}', f'P{outputs[dest]}'],
                                 [str(a)+'LH'[a]+'LH'[a^inverse] for a in (0, 1, 0)])
                    else:
                        # Source drives zero at a=0; while released at a=1
                        # an explicit external pin level reaches feedback.
                        simulate([f'P{columns[0]}', f'P{outputs[source]}', f'P{outputs[dest]}'],
                                 ['0L'+'LH'[inverse], '10'+'LH'[inverse], '11'+'LH'[1^inverse]])

                # Equivalent covers, buffer counterexamples and sequential
                # register behavior share the normal proof engine.
                left, right = blank(), blank()
                for mc in range(8):
                    row(left, mc*8+first_data, 0)
                    row(right, mc*8+first_data, 0, 4)
                    row(right, mc*8+first_data+1, 0, 5)
                right[plane+8:plane+72] = [1]*64
                write(left, 'left.jed')
                write(right, 'right.jed')
                proof = ['--sequential'] if registered else []
                assert 'Equivalent:' in run('jedcompare', [*proof, 'left.jed', 'right.jed'], work)
                right[ac2] = 0
                write(right, 'right.jed')
                assert 'Not equivalent:' in run('jedcompare', [*proof, 'left.jed', 'right.jed'], work, 1)

                # Automatic names and unnamed maps must select the same
                # physical package; explicit incompatible modes must fail.
                write(left, heading='')
                vec = [('C0' if registered else '')+str(a)+'LH'[a]*8 for a in (0, 1)]
                order = prefix+[f'P{columns[0]}', *(f'P{p}' for p in outputs)]
                simulate(order, vec, device=None)
                simulate(order, vec, device=automatic)
                wrong_mode = 'ma' if mode != 'ma' else 'ms'
                run('csim', ['-fl', '-u', library, f'g{size}vp8{wrong_mode}{package}', 'test'], work, 1)
                bits = left.copy()
                bits[syn] = bits[ac0] = 0
                write(bits)
                run('jedcompare', ['test.jed', 'test.jed'], work, 2)
                write(left, qp=28 if pins != 28 else 24)
                run('csim', ['-fl', '-u', library, name, 'test'], work, 1)
                write(left[:-1])
                run('csim', ['-fl', '-u', library, name, 'test'], work, 1)

                if mode == 's':
                    # A center cell with AC1=1 is off and has no array
                    # column. With live product rows its behavior is
                    # unverified, so those maps stay unsupported.
                    refused = 'center AC1=1 with product terms is not supported'
                    for centers in ((0, 1), (1, 0), (1, 1)):
                        bits = left.copy()
                        bits[ac1+3:ac1+5] = centers
                        for heading in ('', name):
                            write(bits, heading=heading)
                            for device in (None, name, automatic):
                                args = ['-fl', '-u', library, *([device] if device else []), 'test']
                                assert refused in run('csim', args, work, 1)
                            assert refused in run('jedcompare', ['test.jed', 'test.jed'], work, 2)
                    # Without live rows (contradictory literals or a
                    # disabled product) the pin is undriven and unread.
                    others = [mc for mc in range(8) if mc not in (3, 4)]
                    for centers, how in itertools.product(((0, 1), (1, 0), (1, 1)),
                                                          ('blank', 'ptd', 'pair')):
                        bits = left.copy()
                        bits[ac1+3:ac1+5] = centers
                        for mc, on in zip((3, 4), centers):
                            if not on:
                                continue
                            if how == 'blank':
                                row(bits, mc*8, 0, 1)
                            elif how == 'ptd':
                                bits[ptd+mc*8] = 0
                            else:
                                row(bits, mc*8, 2, 3, 4)
                        for heading in ('', name):
                            write(bits, heading=heading)
                            for device in (None, name, automatic):
                                simulate([f'P{columns[0]}', *(f'P{outputs[mc]}' for mc in others)],
                                         [str(a)+'LH'[a]*len(others) for a in (0, 1)], device=device)
                            assert 'Equivalent:' in run('jedcompare', ['test.jed', 'test.jed'], work)
                        # The live center remains distinguishable from it.
                        live = [mc for mc, on in zip((3, 4), centers) if not on]
                        if live:
                            other = bits.copy()
                            other[polarity+live[0]] ^= 1
                            write(bits, 'left.jed')
                            write(other, 'right.jed')
                            assert 'Not equivalent:' in run('jedcompare', ['left.jed', 'right.jed'], work, 1)
                    # Normal compiler output leaves unused center AC1 bits
                    # set; those cells have no product rows.
                    for device in (name, automatic):
                        source = (f'Name test;Device {device};pin {columns[0]}=a;'
                                  f'pin {outputs[0]}=q;q=a;')
                        (work / 'test.pld').write_text(source)
                        run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
                        bits = fuses(work / 'test.jed')
                        assert bits[syn] == 1 and bits[ac0] == 0
                        assert bits[ac1+3:ac1+5] == [1, 1]
                        (work / 'test.si').write_text('ORDER: a, q;\nVECTORS:\n0L\n1H\n0L\n')
                        run('csim', ['-fl', '-u', library, 'test'], work)
                        assert 'Equivalent:' in run('jedcompare', ['test.jed', 'test.jed'], work)
                        # A product added to the unused center cell keeps
                        # the map outside the supported configurations.
                        bits[3*8*width+4*width:3*8*width+5*width] = [1]*width
                        bits[ptd+3*8+4] = 1
                        write(bits)
                        assert refused in run('csim', ['-fl', '-u', library, 'test'], work, 1)

                # Compiler and both input paths agree for every output
                # with each buffer configuration and automatic selection.
                for mc, drain in itertools.product(range(8), (0, 1)):
                    pin, output = columns[0], outputs[mc]
                    for device in (name, automatic):
                        source = f'Name test;Device {device};pin {pin}=a;pin {output}=q;q.tec=\'b\'{1-drain};'
                        if registered:
                            source += f'pin {clock}=clock;pin {enable}=enable;q.d=a;'
                            order = ['clock', 'enable', 'a', 'q']
                            vectors = ['000'+('Z' if drain else 'H'), 'C00L', 'C01'+('Z' if drain else 'H'), 'C11Z', 'C00L']
                        elif mode == 'ma':
                            other = next(p for p in columns if p not in outputs and p != pin)
                            source += f'pin {other}=enable;q=a;q.oe=enable;'
                            order = ['enable', 'a', 'q']
                            vectors = ['00Z', '10L', '11'+('Z' if drain else 'H'), '10L']
                        else:
                            source += 'q=a;'
                            # Explicitly configure both center outputs so
                            # the fixture uses the documented AC1=0 state.
                            for center in (3, 4):
                                if center != mc:
                                    source += f"pin {outputs[center]}=center{center};center{center}='b'0;"
                            order, vectors = ['a', 'q'], ['0L', '1'+('Z' if drain else 'H'), '0L']
                        (work / 'test.pld').write_text(source)
                        run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
                        bits = fuses(work / 'test.jed')
                        assert bits[ac2+mc] == 1-drain
                        if mode == 's':
                            assert bits[ac1+3:ac1+5] == [0, 0]
                        for flags in ('-l', '-fl'):
                            simulate(order, vectors, flags, None)
                        (work / 'test.pld').unlink()
    print(f'PASS: {checks} GAL VP8 checks')


if __name__ == '__main__':
    main()
