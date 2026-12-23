#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check ATV5000 model lowering, structural admission and context isolation."""
import ast
import copy
from dataclasses import fields, is_dataclass, replace
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog, decoder, model, syntax
from devlang.decoder_v5000 import generate
from devlang.hardware import Mux, Selector
from csim_atv5000 import CLOCKS, INPUTS, LCLOCKS, PINS
import csim_pls159


def tables(hardware):
    text = generate([hardware]).decode()
    result = {}
    for name, body in re.findall(r'static const \w+ v5_(\w+)_0\[\] = \{\n(.*?)\n\};', text, re.S):
        result[name] = ast.literal_eval('[' + body.replace('{', '[').replace('}', ']') + ']')
    assert result.keys() == {'io', 'buried'}
    return result


def substitute(value, target, replacement):
    """Perturb every shared occurrence without relaxing fixed-device syntax."""
    if value == target:
        return replacement
    if is_dataclass(value):
        return replace(value, **{f.name: substitute(getattr(value, f.name), target, replacement)
                                  for f in fields(value)})
    if isinstance(value, dict):
        return {k: substitute(v, target, replacement) for k, v in value.items()}
    if isinstance(value, (tuple, list)):
        return type(value)(substitute(v, target, replacement) for v in value)
    return value


def blank():
    bits = [0] * 163164
    for mc in range(52):
        for k in (1, 4, 6, 7, 8): bits[162624 + 9 * mc + k] = 1
    return bits


def row(bits, first, width=184, *columns):
    bits[first:first + width] = [1] * width
    for col in columns: bits[first + col] = 0


def registered(mc):
    bits = blank()
    cfg = 162624 + 9 * mc
    bits[cfg] = bits[cfg + 2] = 1
    bits[cfg + 6] = 0
    row(bits, mc * 1840)
    row(bits, mc * 1840 + 1288)
    row(bits, 95680 + mc * 800, 80, INPUTS[1])
    return bits


def jed(bits):
    return '\x02raw*QF163164*QP68*L0 ' + ''.join(map(str, bits)) + '*\x030000\n'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    source = (ROOT / 'devices/families/atv5000.dev').read_text()
    hardware, = model.models(syntax.parse(source))
    graph = tables(hardware)
    captured = []
    default = devcompile.compile_directory(ROOT / 'devices', ['v5000'], decoder_models=captured)
    assert tables(captured[0]) == graph
    before = binary.sections(hardware, ())
    # Independent physical row and selector expectations, including all
    # eight combinations of output mode and A/B/C sharing.
    for mc, cell in enumerate(graph['io']):
        pin, primary, secondary, bus, quadrant, latch_clock, count, buses = cell[:8]
        q, j = divmod(mc, 13)
        number = j if q % 2 else 12 - j
        assert [pin, primary, secondary, bus, quadrant, latch_clock, count, buses] == [
            PINS[mc], 145 + 13*q + number, 93 + 13*q + number, 197 + 13*q + number,
            q, LCLOCKS[q], 13, (1 << 2) | (1 << 6)]
        cfg, glob, local = 162624 + 9*mc, 1840*mc, 95680 + 800*mc
        routes, polarity, latch, data, enable, registers, masks = cell[8:]
        assert routes == [[cfg + 6, 1, 1], [cfg, 1, 1], [cfg + 3, 1, 1]]
        assert polarity == [cfg + 7, 1, 1] and latch == [cfg + 8, 1, 0]
        assert data == [[local + 80*r, 1, 80] for r in range(3)] + [
            [glob + 184*r, 1, 184] for r in (3,)] + [
            [local + 80*r, 1, 80] for r in range(3, 6)] + [[glob + 184*r, 1, 184] for r in (4, 5)] + [
            [local + 80*r, 1, 80] for r in range(6, 9)] + [[glob + 1104, 1, 184]]
        assert enable == [glob + 1288, 1, 184]
        assert registers == [
            [[cfg + 1, 1, 1], [cfg + 2, 1, 1], [glob, 1, 184],
             [glob + 184, 1, 184], [glob + 368, 1, 184], CLOCKS[q]],
            [[cfg + 4, 1, 1], [cfg + 5, 1, 1], [glob + 1656, 1, 184],
             [glob + 1472, 1, 184], [local + 720, 1, 80], CLOCKS[q]]]
        a, b, c = 15, 31 << 4, 15 << 9
        for raw, mask in enumerate(masks):
            comb, separate, shared_c = raw & 1, raw & 2, raw & 4
            extra = c if shared_c else 0
            primary_data = a if separate else a | b | extra
            output = b | extra | (0 if separate else a) if comb else primary_data
            assert mask == [output, a if comb else primary_data, c, b | extra]
            checks += 1
    for cell in graph['buried']:
        pin, q, count, mode, state, data = cell
        j = pin - 69 - q*6
        index = q*6 + (j if q % 2 else 5-j)
        cfg, glob, local = 163092 + 3*index, 137280 + 736*index, 154944 + 320*index
        assert count == 5 and mode == [cfg + 2, 1, 1]
        assert state == [[cfg, 1, 1], [cfg + 1, 1, 1], [glob, 1, 184],
                         [glob + 184, 1, 184], [glob + 368, 1, 184], CLOCKS[q]]
        assert data == [[local + 80*r, 1, 80] for r in range(4)] + [[glob + 552, 1, 184]]
        checks += 1

    # The same retained selector and product objects feed both outputs.
    old = hardware['io'][0]['settings']['input_latch']
    changed = substitute(hardware, old, Selector((old.positions[0] + 1,), old.choices))
    after = binary.sections(changed, ())
    assert before[6] != after[6] and before[7] == after[7]
    assert tables(changed)['io'][0][10] == [old.positions[0] + 1, 1, 0]
    assert decoder.binding(before, 'common') != decoder.binding(after, 'common')
    old = hardware['io'][0]['products']['a'][0]
    changed = substitute(hardware, old, replace(old, first_row=old.first_row + 5))
    after = binary.sections(changed, ())
    assert before[7] != after[7]
    assert tables(changed)['io'][0][11] != graph['io'][0][11]
    assert decoder.binding(before, 'common') != decoder.binding(after, 'common')
    # Pin columns remain live DL data, not duplicate decoder columns.
    changed = copy.deepcopy(hardware)
    feedback = changed['io'][0]['feedback']['primary']
    changed['io'][0]['feedback']['primary'] = replace(feedback, high_column=2, low_column=3)
    after = binary.sections(changed, ())
    assert before[6] != after[6] and tables(changed) == graph
    assert decoder.binding(before, 'common') != decoder.binding(after, 'common')
    changed = copy.deepcopy(hardware)
    changed['input_columns'][1], changed['input_columns'][2] = changed['input_columns'][2], changed['input_columns'][1]
    after = binary.sections(changed, ())
    assert before[6] != after[6] and tables(changed) == graph
    assert decoder.binding(before, 'common') != decoder.binding(after, 'common')
    checks += 4
    bad_alias = Mux(hardware['io'][0]['settings']['output_mode'],
                    dict(combinational=hardware['io'][0]['products']['a'],
                         registered=hardware['io'][0]['products']['a']))
    for key, value in [('primary_alias_data', bad_alias), ('independent_bus', 'missing'),
                       ('bus_source', False), ('latch', dict(source=False, transparent=1, power_up='low'))]:
        changed = copy.deepcopy(hardware)
        changed['io'][0][key] = value
        try: generate([changed])
        except syntax.Error: checks += 1
        else: raise AssertionError(('accepted invalid graph', key))

    with tempfile.TemporaryDirectory(prefix='devdecoders-v5000-') as temp:
        work = Path(temp)
        def run(tool, args, code=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=90)
            checks += 1
            assert p.returncode == code, (args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr
        (work / 'test.jed').write_text(jed(registered(0)))
        (work / 'test.si').write_text('ORDER:P2,P1,P4;\nVECTORS:00L\n01L\n11H\n00H\n10L\n')
        explicit = devcompile.compile_text(source)
        archive = devcompile.compile_directory(ROOT / 'devices', ['v5000'], hardware=False)
        for label, data in [('explicit', explicit), ('default', default), ('archive', archive)]:
            lib = work / (label + '.dl')
            lib.write_bytes(data)
            run('csim', ['-fl', '-u', lib, 'test'])
            run('jedcompare', ['--sequential', '-u', lib, 'test.jed', 'test.jed'])
        original = catalog.entries(default)[0]['image']
        renamed = work / 'renamed.dl'
        renamed.write_bytes(catalog.pack_library([dict(name='customv5', image=original)]))
        run('csim', ['-fl', '-u', renamed, 'customv5', 'test'])
        run('jedcompare', ['--sequential', '-u', renamed, '-d', 'customv5', 'test.jed', 'test.jed'])
        changed = catalog.records(original)
        changed[6][0][7] ^= 2
        renamed.write_bytes(catalog.pack_library([dict(name='customv5', image=binary.image(changed))]))
        text = run('csim', ['-fl', '-u', renamed, 'customv5', 'test'], 1)
        text += run('jedcompare', ['--sequential', '-u', renamed, '-d', 'customv5', 'test.jed', 'test.jed'], 2)
        assert 'does not match generated ATV5000 model' in text
        def mutant(label, edit, admitted=False):
            parts = catalog.records(original)
            edit(parts)
            lib = work / (label + '.dl')
            lib.write_bytes(catalog.pack_library([dict(name='v5000', image=binary.image(parts))]))
            text = run('csim', ['-fl', '-u', lib, 'test'], 0 if admitted else 1)
            text += run('jedcompare', ['--sequential', '-u', lib, 'test.jed', 'test.jed'], 0 if admitted else 2)
            if not admitted: assert 'does not match generated ATV5000 model' in text
        mutant('workspace', lambda p: p[6][0].__setitem__(9, 37), True)
        mutant('column', lambda p: p[6][0].__setitem__(7, p[6][0][7] ^ 2))
        mutant('row', lambda p: p[7][0].__setitem__(10, p[7][0][10] ^ 1))
        def change_selector(parts):
            record = next(r for r in parts[6] if r[11] and int.from_bytes(r[2:4], 'little') == 4)
            record[12] ^= 1
        mutant('selector', change_selector)
        mutant('clock', lambda p: p[10][1].__setitem__(2, p[10][1][2] ^ 1))
        mutant('missing', lambda p: p[7].pop())
        mutant('duplicate', lambda p: p[7].append(p[7][-1]))
        (work / 'test.si').write_text('ORDER:P2,P1,P4;\nVECTORS:00L\n01L\n11H\n00H\n10H\n')
        assert 'user expected' in run('csim', ['-fl', '-u', library, 'test'], 1)
        maps = []
        for mc in (0, 26):
            path = work / f'v{mc}.jed'
            path.write_text(jed(registered(mc)))
            maps.append(path)
        bits = csim_pls159.blank()
        csim_pls159.term(bits, 0, [0], [52 - 2*i for i in range(8)])
        csim_pls159.term(bits, 1, [1], [53 - 2*i for i in range(8)])
        path = work / 'pls.jed'
        path.write_text(csim_pls159.jed(bits))
        maps.append(path)
        for reverse in (0, 1): run('v5000_model_seq_test', [library, *maps, reverse])
    print(f'PASS: {checks} ATV5000 lowering, admission and context checks')


if __name__ == '__main__':
    main()
