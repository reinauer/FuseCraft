#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Exercise native gate lowering and reject unrepresentable hardware."""
import json
import re
from pathlib import Path
import subprocess
import struct
import sys
import tempfile


def netlist(ports, cells, properties=''):
    definitions = {}
    for kind, pins in cells:
        definitions[kind] = list(pins)
    result = ['(edif test (edifVersion 2 0 0) (edifLevel 0)',
              '(keywordMap (keywordLevel 0)) '
              '(library cells (edifLevel 0) (technology (numberDefinition))']
    for index, (kind, pins) in enumerate(definitions.items()):
        result.append(f'(cell (rename c{index} "{kind}") (cellType GENERIC) '
                      '(view netlist (viewType NETLIST) (interface')
        for pin in pins:
            direction = 'OUTPUT' if pin in ('Y', 'Q') or kind in ('GND', 'VCC') else 'INPUT'
            result.append(f'(port {pin} (direction {direction}))')
        result.append(')))')
    result.append(') (library work (edifLevel 0) (technology (numberDefinition)) '
                  '(cell top (cellType GENERIC) '
                  '(view netlist (viewType NETLIST) (interface')
    nets = {}
    for index, (name, direction, _) in enumerate(ports):
        result.append(f'(port (rename p{index} "{name}") (direction {direction}))')
        nets.setdefault(name, []).append(f'(portRef p{index})')
    result.append(') (contents')
    kinds = list(definitions)
    for index, (kind, pins) in enumerate(cells):
        result.append(f'(instance i{index} (viewRef netlist '
                      f'(cellRef c{kinds.index(kind)} (libraryRef cells))))')
        for pin, name in pins.items():
            if name is None:
                continue
            nets.setdefault(name, []).append(f'(portRef {pin} (instanceRef i{index}))')
    for index, ends in enumerate(nets.values()):
        result.append(f'(net n{index} (joined {" ".join(ends)}))')
    result.append(f'{properties})))) (design test (cellRef top (libraryRef work))))')
    return '\n'.join(result)


def main():
    converter, library = map(str, map(Path, sys.argv[1:3]))
    with tempfile.TemporaryDirectory(prefix='fusecraft-rtl-edif-') as tmp:
        root = Path(tmp)
        def run(ports, cells, device='g22v10', error=None, properties='', pins=None,
                active_library=None):
            (root / 'test.edf').write_text(netlist(ports, cells, properties))
            (root / 'test.pins').write_text(pins if pins is not None else ''.join(
                f'{name} : {pin}\n' for name, _, pin in ports))
            for name in ('test.synth', 'test.json'):
                (root / name).unlink(missing_ok=True)
            command = [converter, str(root / 'test.edf'), str(root / 'test.pins'),
                       str(active_library or library), device, 'test', str(root / 'test.synth'),
                       str(root / 'test.json')]
            result = subprocess.run(command, capture_output=True, text=True)
            if error:
                assert result.returncode != 0, (error, result.stderr)
                assert error in result.stderr, (error, result.stderr)
                assert not (root / 'test.synth').exists()
                assert not (root / 'test.json').exists()
                return None, result.stderr
            assert result.returncode == 0, result.stderr
            return (root / 'test.synth').read_text(), json.loads(
                (root / 'test.json').read_text())

        comb = [('Field', 'INPUT', 2), ('field', 'INPUT', 3),
                ('y[0]', 'OUTPUT', 14)]
        source, mapping = run(comb, [
            ('$_XOR_', {'A': 'Field', 'B': 'field', 'Y': 'tmp'}),
            ('$_NOT_', {'A': 'tmp', 'Y': 'y[0]'})])
        assert len({s['symbol'].lower() for s in mapping['signals']}) == 3
        assert all(len(s['symbol']) <= 31 for s in mapping['signals'])
        assert len([line for line in source.splitlines() if line.startswith('PIN ')]) == 3
        assert 'NODE' not in source and ' $ ' in source
        for field in ('PartNo', 'Revision', 'Date', 'Designer', 'Company',
                      'Assembly', 'Location'):
            assert f'\n{field};\n' in source, field
        run(comb, [('$_BUF_', {'A': 'Field', 'Y': 'y[0]'}),
                   ('VCC', {'P': None}), ('GND', {'G': None})])
        # A custom library must not silently inherit fixed routing from the
        # shipped profile after a pin's true column has changed.
        changed = bytearray(Path(library).read_bytes())
        for index in range(1000):
            entry = 199 + 26 * index
            if changed[entry:entry + 17].split(b'\0')[0] == b'g22v10':
                image = struct.unpack_from('<I', changed, entry + 22)[0]
                pins_offset = struct.unpack_from('<I', changed, image + 6 * 20 + 8)[0]
                changed[image + pins_offset + 7] ^= 1
                break
        else:
            raise AssertionError('g22v10 is missing from the test library')
        (root / 'changed.dl').write_bytes(changed)
        run(comb, [], active_library=root / 'changed.dl',
            error='does not match the generated RTL model')
        for gate in ('BUF', 'NOT', 'AND', 'NAND', 'OR', 'NOR', 'XOR', 'XNOR',
                     'ANDNOT', 'ORNOT', 'MUX', 'NMUX', 'AOI3', 'OAI3', 'AOI4', 'OAI4'):
            pins = {'A': 'Field', 'Y': 'y[0]'}
            if gate not in ('BUF', 'NOT'): pins['B'] = 'field'
            if gate in ('MUX', 'NMUX'): pins['S'] = 'Field'
            if gate.startswith(('AOI', 'OAI')): pins['C'] = 'Field'
            if gate.endswith('4'): pins['D'] = 'field'
            source, _ = run(comb, [(f'$_{gate}_', pins)])
            if gate in ('XOR', 'XNOR'): assert ' $ ' in source

        registered = [('clk', 'INPUT', 1), ('d', 'INPUT', 2), ('q', 'OUTPUT', 14)]
        dff = ('$_DFF_P_', {'C': 'clk', 'D': 'd', 'Q': 'q'})
        source, _ = run(registered, [dff])
        assert '.d =' in source and '.ck' not in source
        assert ".ar = 'b'0;" in source and ".sp = 'b'0;" in source
        source, _ = run(registered, [dff], device='g16v8')
        assert '.ar =' not in source and '.sp =' not in source
        for device, clk, data, output in [('g20v8', 1, 2, 15),
                                          ('g20v8lcc', 2, 3, 18),
                                          ('g22v10lcc', 2, 3, 17)]:
            run([('clk', 'INPUT', clk), ('d', 'INPUT', data),
                 ('q', 'OUTPUT', output)], [dff], device=device)
        for device in ('p10l8', 'p10h8', 'p10p8'):
            run([('a', 'INPUT', 2), ('b', 'INPUT', 3), ('y', 'OUTPUT', 12)],
                [('$_AND_', {'A': 'a', 'B': 'b', 'Y': 'y'})], device=device)
        run(registered, [('$_DFF_N_', dff[1])], error='rising-edge clock')
        run([('clk', 'INPUT', 3), *registered[1:]], [dff], error='rising-edge clock')
        run(registered, [dff], properties='(property INIT (string "0"))',
            error='initial state')
        run(comb, [('$_UNKNOWN_', {'A': 'Field', 'Y': 'y[0]'})],
            error='unsupported RTL cell')
        run(comb, [('X', {'Y': 'y[0]'})], error='unsupported RTL cell')
        run(registered, [('$_DLATCH_P_', {'E': 'clk', 'D': 'd', 'Q': 'q'})],
            error='unsupported latch')
        run(comb, [('$_BUF_', {'A': 'absent', 'Y': 'y[0]'})],
            error='undriven or unresolved')
        run(comb, [('$_BUF_', {'A': 'loop', 'Y': 'y[0]'}),
                   ('$_NOT_', {'A': 'y[0]', 'Y': 'loop'})], error='combinational cycle')
        run(comb, [('$_BUF_', {'A': 'Field', 'Y': 'y[0]'}),
                   ('$_NOT_', {'A': 'field', 'Y': 'y[0]'})], error='multiple drivers')
        run(comb, [], pins='Field : 2\nfield : 3\n', error='needs a pin constraint')
        run(comb, [], pins='Field : 2\nfield : 2\ny[0] : 14\n',
            error='duplicate pin or signal')
        run(comb, [], pins='Field : 2\nfield : 3\ny[0] : 12\n',
            error='cannot carry signal')

        resets = [*registered, ('rst', 'INPUT', 3), ('other', 'OUTPUT', 15)]
        ar = ('$_DFF_PP0_', {'C': 'clk', 'D': 'd', 'R': 'rst', 'Q': 'q'})
        run(resets, [ar, ('$_DFF_P_', {'C': 'clk', 'D': 'd', 'Q': 'other'})],
            error='also reset registers without a reset')
        source, _ = run(resets, [ar, ('$_DFF_PP0_',
            {'C': 'clk', 'D': 'd', 'R': 'rst', 'Q': 'other'})])
        assert source.count('.ar =') == 2
        assert ".ar = 'b'0;" not in source
        assert source.count(".sp = 'b'0;") == 2
        run(registered + [('rst', 'INPUT', 3)], [ar], device='g16v8',
            error='unsupported asynchronous reset')
        source, mapping = run(registered,
            [('$_DFF_P_', {'C': 'clk', 'D': 'd', 'Q': 'state'}),
             ('$_AND_', {'A': 'state', 'B': 'd', 'Y': 'q'})])
        internal = [s for s in mapping['signals'] if s['internal']]
        assert len(internal) == 1 and internal[0]['pin'] not in (1, 2, 14)
        assert '.oe = \'b\'0;' in source
        source, mapping = run(registered,
            [('$_DFF_P_', {'C': 'clk', 'D': 'd', 'Q': 'state'}),
             ('$_AND_', {'A': 'state', 'B': 'd', 'Y': 'q'})], device='g16v8')
        assert [s for s in mapping['signals'] if s['internal']][0]['direction'] == 'output'
        assert '.oe = \'b\'0;' not in source
        # The complement of a register takes the register into the
        # macrocell of its pin, active low, on both architectures.
        for device in ('g22v10', 'g16v8'):
            source, mapping = run(registered,
                [('$_DFF_P_', {'C': 'clk', 'D': 'd', 'Q': 'state'}),
                 ('$_NOT_', {'A': 'state', 'Y': 'q'})], device=device)
            assert not [s for s in mapping['signals'] if s['internal']], mapping
            assert re.search(r'(?m)^PIN 14 = !(\w+);$', source), source
            symbol = re.search(r'(?m)^PIN 14 = !(\w+);$', source).group(1)
            assert f'{symbol}.d = ' in source and f'\n{symbol} = ' not in source, source
        # Reading a bidirectional combinational port must read the pad,
        # including when its own driver is disabled, not substitute A.
        bidirectional = [('a', 'INPUT', 2), ('en', 'INPUT', 3),
                         ('pad', 'INOUT', 14), ('mirror', 'OUTPUT', 15)]
        source, mapping = run(bidirectional, [
            ('$_TBUF_', {'A': 'a', 'E': 'en', 'Y': 'pad'}),
            ('$_BUF_', {'A': 'pad', 'Y': 'mirror'})])
        pad_symbol = next(s['symbol'] for s in mapping['signals'] if s['name'] == 'pad')
        assert f'= {pad_symbol};' in source and f'{pad_symbol}.oe =' in source
        # An output-only pad fed from a register retains register feedback
        # for D and other outputs even while that pad is in high impedance.
        ports = [('clk', 'INPUT', 1), ('en', 'INPUT', 2),
                 ('q', 'OUTPUT', 14), ('mirror', 'OUTPUT', 15)]
        feedback = [('$_NOT_', {'A': 'state', 'Y': 'next'}),
                    ('$_DFF_P_', {'C': 'clk', 'D': 'next', 'Q': 'state'}),
                    ('$_TBUF_', {'A': 'state', 'E': 'en', 'Y': 'q'}),
                    ('$_BUF_', {'A': 'state', 'Y': 'mirror'})]
        source, mapping = run(ports, feedback)
        q_symbol = next(s['symbol'] for s in mapping['signals'] if s['name'] == 'q')
        assert not any(s['internal'] for s in mapping['signals'])
        assert f'!({q_symbol})' in source and f'= {q_symbol};' in source
        assert f'{q_symbol}.d =' in source and f'{q_symbol}.oe =' in source
        ports[2] = ('q', 'INOUT', 14)
        feedback[3] = ('$_BUF_', {'A': 'q', 'Y': 'mirror'})
        run(ports, feedback, error='registered bidirectional pad feedback')
        tri = [*registered, ('oe_n', 'INPUT', 11)]
        cells = [('$_DFF_P_', {'C': 'clk', 'D': 'd', 'Q': 'state'}),
                 ('$_NOT_', {'A': 'oe_n', 'Y': 'enable'}),
                 ('$_TBUF_', {'A': 'state', 'E': 'enable', 'Y': 'q'})]
        source, mapping = run(tri, cells, device='g16v8')
        assert not any(s['internal'] for s in mapping['signals'])
        assert source.count('.d =') == 1
        cells[1] = ('$_BUF_', {'A': 'oe_n', 'Y': 'enable'})
        run(tri, cells, device='g16v8', error='active-low pin 11')
        # Mixed always-enabled and explicitly gated V8 register outputs
        # cannot have independent enables on the shared package control.
        cells[1] = ('$_NOT_', {'A': 'oe_n', 'Y': 'enable'})
        cells.append(('$_DFF_P_', {'C': 'clk', 'D': 'd', 'Q': 'other'}))
        run(tri + [('other', 'OUTPUT', 15)], cells, device='g16v8',
            error='all registered outputs share')
        for device, clock, data, reset, output in [
                ('f1502ispplcc44', 43, 4, 1, 16),
                ('f1504ispplcc44', 43, 4, 1, 16),
                ('f1508ispplcc84', 83, 4, 1, 16),
                ('xc9536xlpc44', 5, 1, 2, 19),
                ('lc4032v-tq44', 39, 2, 3, 14)]:
            ports = [('clk', 'INPUT', clock), ('d', 'INPUT', data),
                     ('rst', 'INPUT', reset), ('q', 'OUTPUT', output)]
            source, mapping = run(ports, [
                ('$_DFF_NP1_', {'C': 'clk', 'D': 'd', 'R': 'rst', 'Q': 'state'}),
                ('$_NOT_', {'A': 'state', 'Y': 'q'})], device=device)
            assert 'PINNODE =' in source and '.ck = !(' in source and '.ap =' in source
            state = [s for s in mapping['signals'] if s['internal']]
            assert len(state) == 1 and state[0]['pin'] == 0
        print('native RTL EDIF lowering checks passed')


if __name__ == '__main__':
    main()
