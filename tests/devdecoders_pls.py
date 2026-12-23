#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check sequencer graph generation, library admission and state isolation."""
import ast
import copy
import importlib
import itertools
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
from devlang import binary, catalog, decoder, model, syntax
from devlang.decoder_pls import generate
from devlang.hardware import Array, Mux, Selector
from devlang.pls155 import Logic, RoutedSum


def table(text):
    """Parse emitted C arrays without importing the graph lowering helpers."""
    result = {}
    for name, body in re.findall(r'static const \w+ pls_(\w+)_0\[\] = \{\n(.*?)\n\};', text, re.S):
        body = re.sub(r'\b(DEVPLS_\w+)\b', r'"\1"', body)
        result[name] = ast.literal_eval('[' + body.replace('{', '[').replace('}', ']') + ']')
    assert result.keys() == {'expr', 'refs', 'ends', 'cols', 'pins'}
    return result


def evaluate(graph, source, bits, pins, pads):
    if source < 0:
        return 1 - evaluate(graph, -source, bits, pins, pads)
    if source >= 2048:
        return pads[source - 2048]
    if source >= 1024:
        return pins[source - 1024]
    first, width, count, offset, operation, value = graph['expr'][source - 1]
    refs = graph['refs'][offset:offset + count]
    if operation == 'DEVPLS_CONSTANT':
        return value
    if operation == 'DEVPLS_PRODUCT':
        terms = []
        for pin, high, low in graph['cols']:
            if bits[first + high] == value: terms.append(pins[pin])
            if bits[first + low] == value: terms.append(1 - pins[pin])
        if 0 in terms: return 0
        assert bits[first + 32] != value, 'this fixture does not connect complement feedback'
        return int(all(terms))
    if operation == 'DEVPLS_MUX':
        choice = sum(bits[first + k] << k for k in range(width))
        return evaluate(graph, refs[choice], bits, pins, pads)
    if operation == 'DEVPLS_ROUTED_SUM':
        refs = [r for row, r in enumerate(refs) if bits[first + row * width] == value]
    values = (evaluate(graph, r, bits, pins, pads) for r in refs)
    return int(all(values) if operation == 'DEVPLS_AND' else any(values))


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='devdecoders-pls-') as temp:
        work = Path(temp)

        def run(tool, args, code=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == code, (args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        maps = []
        for family in (155, 157, 159):
            oracle = importlib.import_module(f'csim_pls{family}')
            name = f'f{family}'
            source = (ROOT / f'devices/families/pls{family}.dev').read_text()
            hardware, = model.models(syntax.parse(source))
            tables = []
            explicit = devcompile.compile_text(source, decoder_models=tables)
            graph = table(decoder.generate(tables).decode())
            selected = []
            default = devcompile.compile_directory(ROOT / 'devices', [name], decoder_models=selected)
            assert table(decoder.generate(selected).decode()) == graph
            assert graph['cols'] == [[pin, col, col + 1] for pin, col in oracle.COLUMNS.items()]
            products = {(row[0], row[1]) for row in graph['expr'] if row[4] == 'DEVPLS_PRODUCT'}
            assert products == {(54 * r, 54) for r in range(32)} | {(1728 + 33 * r, 33) for r in range(11)}
            assert {e[1] for e in graph['ends'] if e[2] == 'DEVPLS_REGISTER'} == set(oracle.F_PINS)

            # The graph's JK equations are exercised independently from
            # both DL lowering and the native simulation frame builder.
            bits = oracle.blank()
            oracle.term(bits, 0, [0], [52 - 2 * i for i in range(len(oracle.F_PINS))])
            oracle.term(bits, 1, [2], [53 - 2 * i for i in range(len(oracle.F_PINS))])
            for j, k, q in itertools.product((0, 1), repeat=3):
                pins = dict.fromkeys(range(1, 21), 0)
                pins.update({2: j, 3: k, **dict.fromkeys(oracle.F_PINS, q)})
                pads = dict.fromkeys(oracle.F_PINS, 1 - q)
                for endpoint in graph['ends']:
                    if endpoint[2] != 'DEVPLS_REGISTER': continue
                    assert endpoint[3:] == [1, 1, 1]
                    assert evaluate(graph, endpoint[0], bits, pins, pads) == (j and not q or not k and q)
                    checks += 1

            # Paired mutations of shared physical fields must alter the
            # DL and graph together. The public fixed-device validator is
            # deliberately unchanged; these perturb retained model objects.
            changed = copy.deepcopy(hardware)
            changed['columns'][2], changed['columns'][3] = changed['columns'][3], changed['columns'][2]
            altered = table(generate([changed]).decode())
            assert altered['cols'][:2] == [[2, 2, 3], [3, 0, 1]]
            before, after = binary.sections(hardware, ()), binary.sections(changed, ())
            assert before[6] != after[6] and before[7] == after[7]
            assert decoder.binding(before, 'common') != decoder.binding(after, 'common')
            assert altered['expr'] == graph['expr'] and altered['ends'] == graph['ends']

            changed = copy.deepcopy(hardware)
            cell = changed['cells'][0]
            cell['sum'] = RoutedSum(cell['sum'].array, cell['sum'].column - 1)
            cell['output'] = Mux(cell['polarity'], dict(active_low=Logic('not', (cell['sum'],)), active_high=cell['sum']))
            altered = table(generate([changed]).decode())
            before, after = binary.sections(hardware, ()), binary.sections(changed, ())
            assert before[7] != after[7] and altered['expr'] != graph['expr']
            old_nodes = [n for n in before[7] if int.from_bytes(n[2:4], 'little') == oracle.B_PINS[0] and n[4] == 0]
            new_nodes = [n for n in after[7] if int.from_bytes(n[2:4], 'little') == oracle.B_PINS[0] and n[4] == 0]
            assert [int.from_bytes(n[14:18], 'little') for n in new_nodes] == [int.from_bytes(n[14:18], 'little') - 1 for n in old_nodes]
            assert decoder.binding(before, 'common') != decoder.binding(after, 'common')

            changed = copy.deepcopy(hardware)
            cell = changed['cells'][0]
            cell['polarity'] = Selector(cell['polarity'].positions, dict(active_low=1, active_high=0))
            cell['output'] = Mux(cell['polarity'], cell['output'].sources)
            altered = table(generate([changed]).decode())
            before, after = binary.sections(hardware, ()), binary.sections(changed, ())
            assert before[7] != after[7] and graph['refs'] != altered['refs']
            assert decoder.binding(before, 'common') != decoder.binding(after, 'common')

            for bad in (Logic('xor', (0, 1)), 2,
                        Array('bad', 1, 33, 2100).product(0),
                        Mux(Selector((2108,), dict(a=0, b=1)), dict(a=0, b=1))):
                changed = copy.deepcopy(hardware)
                changed['cells'][0]['output'] = bad
                try: generate([changed])
                except syntax.Error: checks += 1
                else: raise AssertionError(('accepted invalid graph', bad))

            # Runtime admission uses independent maps and all three library
            # forms; metadata differences are separate from live mutations.
            bits = oracle.blank()
            oracle.term(bits, 0, [0], [33 + len(oracle.B_PINS)])
            oracle.control(bits, 1761 if family == 157 else 1728)
            bits[2103 if family == 159 else 2097 if family == 157 else 2099] = 1
            (work / 'test.jed').write_text(oracle.jed(bits))
            (work / 'test.si').write_text(f'ORDER:P2,P{oracle.B_PINS[0]};\nVECTORS:0L\n1H\n0L\n')
            archive = devcompile.compile_directory(ROOT / 'devices', [name], hardware=False)
            for label, data in [('explicit', explicit), ('default', default), ('archive', archive)]:
                lib = work / f'{name}-{label}.dl'
                lib.write_bytes(data)
                run('csim', ['-fl', '-u', lib, 'test'])
                run('jedcompare', ['--sequential', '-u', lib, 'test.jed', 'test.jed'])
            original = catalog.entries(default)[0]['image']
            def mutant(label, edit, admitted=False):
                parts = catalog.records(original)
                edit(parts)
                lib = work / f'{name}-{label}.dl'
                lib.write_bytes(catalog.pack_library([dict(name=name, image=binary.image(parts))]))
                text = run('csim', ['-fl', '-u', lib, 'test'], 0 if admitted else 1)
                comparison = run('jedcompare', ['--sequential', '-u', lib, 'test.jed', 'test.jed'], 0 if admitted else 2)
                if not admitted:
                    assert 'does not match generated sequencer model' in text + comparison
            mutant('prom', lambda p: p[3][0].__setitem__(9, 7), True)
            mutant('workspace', lambda p: p[6][0].__setitem__(9, 37), True)
            mutant('pin-column', lambda p: p[6][1].__setitem__(7, p[6][1][7] ^ 2))
            mutant('node-polarity', lambda p: p[7][-3].__setitem__(5, p[7][-3][5] ^ 1))
            mutant('link', lambda p: p[10][0].__setitem__(10, 0))

            # All registers follow P2; asynchronous P3 wins over P4 in
            # both banks, with P11 retaining its active-low enable policy.
            bits = oracle.blank()
            bits[2104:2108] = [0, 1, 0, 1]
            oracle.term(bits, 0, [0], [52 - 2 * i for i in range(len(oracle.F_PINS))])
            oracle.term(bits, 1, [1], [53 - 2 * i for i in range(len(oracle.F_PINS))])
            if family == 155:
                oracle.term(bits, 30, [2], [45, 44])
                oracle.term(bits, 31, [4], [43, 42])
            elif family == 157:
                for bank in range(2): oracle.async_controls(bits, bank, [2], [4])
            else:
                for bank in range(2):
                    oracle.control(bits, 1959 + 66 * bank, [2])
                    oracle.control(bits, 1926 + 66 * bank, [4])
            path = work / f'{name}.jed'
            path.write_text(oracle.jed(bits))
            maps.append(path)
        run('pls_model_seq_test', [library, *maps])
    print(f'PASS: {checks} sequencer graph, admission and context checks')


if __name__ == '__main__':
    main()
