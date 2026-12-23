#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Placement, control pins and feedback in the graph JSON, per family.

    jedsim_graph_metadata.py BIN_DIR

For a map of each family the decoder reads, jedsim --format=graph-json
must name the macrocell of every register and driven pad where the
decoder knows it, give the pin of a clock, reset or enable that comes
straight from a package pin, and say which states logic reads back:

  - XC9500 and XC9500XL: every register and output pad has its FBn_m
    cell, the pad cell is the cell of its register, and the registers of
    the regs-* maps are clocked from a global clock pin;
  - ispMACH 4000 (the SEQ configuration of jed4k_decode.py): the cells
    of the registers and latch of A6 to A11 and A13, the input register
    of A11 read back by A12, block clocks from the clock pin and a cell
    on every output pad;
  - ATF150x (designs of jedsim_equations.py): MCn cells and pin clocks;
  - the CPLD readers that build the graph from equations: the buried
    nodes they name are the cells of their storage;
  - PAL and GAL: the clock pin of a registered output, no cell, since
    the pin names the macrocell, and feedback only for the register
    whose state the array reads.

Every graph also lists the supply and unconnected pins of its package,
never a pin the map uses: from the package tables of XC9500 and
ispMACH 4000, from the library entry of the device otherwise.
"""
import gzip
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT.parent / 'src/sim/pld/tests'))

BIN = Path(sys.argv[1]).resolve()
LIBRARY = BIN.parent / 'share/fusecraft/fusecraft.dl'
ENV = dict(os.environ, FUSECRAFT_SHARE=str(LIBRARY.parent))
ENV.pop('LIBCUPL', None)


def tool(name):
    return str(BIN / (name + ('.exe' if os.name == 'nt' else '')))


def graph(path, *options):
    p = subprocess.run([tool('jedsim'), *options, '--equations', '--no-names',
                        '--format=graph-json', str(path)], env=ENV, capture_output=True,
                       encoding="utf-8", errors="replace", timeout=300)
    assert p.returncode == 0, (path, p.stderr[-2000:])
    return json.loads(p.stdout)


def registers(g):
    return [r for r in g['storage']]


def package(g):
    """The supply pins by net and the unconnected pins, checked against
    the ports: no pin is both, and every pin is in the package."""
    used = {p['pin'] for p in g['ports']}
    power, nc = {}, set()
    for p in g['power']:
        assert set(p) == {'pin', 'net', 'ball'} and 0 < p['pin'] <= g['npins'], p
        power.setdefault(p['net'], set()).add(p['pin'])
    for p in g['nc']:
        assert set(p) == {'pin', 'ball'} and 0 < p['pin'] <= g['npins'], p
        nc.add(p['pin'])
    pins = [p['pin'] for p in g['power'] + g['nc']]
    assert len(pins) == len(set(pins)) and not used & set(pins), (g['device'], pins, used)
    return power, nc


def xc9500(work):
    count = 0
    for sub in ('xc9500', 'xc95xl'):
        for src in sorted((ROOT / sub).glob('regs-*.jed.gz')):
            path = work / src.name[:-3]
            path.write_bytes(gzip.decompress(src.read_bytes()))
            g = graph(path)
            regs = registers(g)
            assert regs, path
            cells = {r['q']: r['cell'] for r in regs}
            for r in regs:
                assert re.fullmatch(r'FB\d+_\d+', r['cell']), (path, r)
            assert any('clock_pin' in r for r in regs), (path.name, regs)
            nets = {n[0]: n for n in g['nodes']}
            for p in g['ports']:
                if not p['output']:
                    continue
                assert re.fullmatch(r'FB\d+_\d+', p.get('cell', '')), (path, p)
                # A pad driven by a register (through inverters) shows its cell.
                n = p['data']
                while n in nets and nets[n][1] in ('wire', 'not'):
                    n = nets[n][2]
                if n in cells:
                    assert p['cell'] == cells[n], (path.name, p, cells[n])
            power, _ = package(g)
            assert set(power) == {'GND', 'VCCINT', 'VCCIO'}, (path.name, power)
            count += 1
    assert count >= 2, count
    return count


def xc9500_packages(work):
    """The package tables of the projections: supply and NC balls."""
    import jedsim_packages
    cwd = os.getcwd()
    os.chdir(work)
    try:
        found = {}
        for path, count, meta in jedsim_packages.images():
            g = graph(work / path)
            power, nc = package(g)
            assert {'GND', 'VCCINT', 'VCCIO'} <= set(power), (g['device'], power)
            found[g['device']] = (power, nc, g)
    finally:
        os.chdir(cwd)
    power, nc, g = found['xc9536xlcs48']
    assert {k: len(v) for k, v in power.items()} == {'GND': 3, 'VCCINT': 2, 'VCCIO': 1}, power
    balls = {p['pin']: p['ball'] for p in g['power'] + g['nc']}
    assert sorted(balls[p] for p in power['GND']) == ['A5', 'D1', 'F3'], balls
    assert sorted(balls[p] for p in nc) == ['C4', 'D4'], balls
    power, nc, _ = found['xc95108tq100']
    assert power == {'GND': {21, 31, 44, 62, 69, 75, 84, 100}, 'VCCIO': {26, 38, 51, 88},
                     'VCCINT': {5, 57, 98}} and not nc, (power, nc)
    return len(found)


def lc4k(work):
    import jed4k_decode
    (work / 'seq.cfg').write_text(jed4k_decode.SEQ, encoding='utf-8')
    subprocess.run([tool('jededit'), '--config', 'seq.cfg', '-o', 'seq.jed'], cwd=work, env=ENV,
                   check=True, capture_output=True, timeout=120)
    g = graph(work / 'seq.jed')
    by_cell = {r['cell']: r for r in registers(g)}
    for k in (6, 7, 8, 9, 10, 11, 13):
        assert f'A_M{k}' in by_cell, (k, sorted(by_cell))
    for k in (6, 7, 9, 10, 13):
        assert 'clock_pin' in by_cell[f'A_M{k}'], by_cell[f'A_M{k}']
    assert by_cell['A_M11']['feedback'] == 1, by_cell['A_M11']
    outputs = {p['pin']: p for p in g['ports'] if p['output']}
    assert outputs and all(re.fullmatch(r'A_M\d+', p.get('cell', '')) for p in outputs.values()), \
        outputs
    power, nc = package(g)
    assert power == {'GND': {13, 37}, 'GNDIO': {5, 29}, 'VCC': {12, 36}, 'VCCIO': {6, 30}}, power
    assert not nc, nc
    return 1


def atf150x(work):
    import jedsim_equations as je
    runner = je.Runner(BIN, LIBRARY, work)
    count = 0
    for k, (device, body) in enumerate(je.ATF):
        jed = runner.compile(device, body, f'atf-{k}')
        if not jed:
            continue
        g = graph(jed)
        regs = registers(g)
        for r in regs:
            assert re.fullmatch(r'MC\d+', r['cell']), (device, r)
        for p in g['ports']:
            if p['output']:
                assert re.fullmatch(r'MC\d+', p.get('cell', '')), (device, p)
        power, _ = package(g)
        if g['device'] == 'f1502plcc44':
            assert power == {'VCC': {3, 15, 23, 35}, 'GND': {10, 22, 30, 42}}, power
        assert set(power) == {'VCC', 'GND'}, (g['device'], power)
        count += bool(regs)
    assert count, 'no ATF150x design with registers'
    return count


def equation_families(work):
    import jedsim_cr2
    import jedsim_flash370
    import jedsim_ultra37k
    import jedsim_isplsi
    import jedsim_max7000
    import jedsim_max9000
    cwd = os.getcwd()
    os.chdir(work)
    count = 0
    try:
        for module, file in [(jedsim_max7000, 'm7.pof'), (jedsim_max9000, 'm9.pof'),
                             (jedsim_isplsi, 'lsi.jed'), (jedsim_flash370, 'flash.jed'), (jedsim_ultra37k, 'ultra.jed'),
                             (jedsim_cr2, 'cr.jed')]:
            named = 0
            for name, meta in module.images():
                g = graph(work / file)
                power, _ = package(g)
                # Of these, only the MAX 7000 parts up to the EPM7128 have
                # a library entry with their supply pins (doc/jed-tools.md).
                if module is jedsim_max7000 and g['device'] == 'epm7032splcc44':
                    assert power == {'VCC': {3, 15, 23, 35}, 'GND': {10, 22, 30, 42}}, power
                elif module is not jedsim_max7000:
                    assert not power and not g['nc'], (g['device'], power)
                for r in registers(g):
                    if r.get('cell'):
                        named += 1
                        assert 'cell' in r and re.fullmatch(r'[A-Za-z]+[\w]*\d', r['cell']), r
                if named:
                    break
            assert named, module.__name__
            count += 1
    finally:
        os.chdir(cwd)
    return count


def pal(work):
    from devices import DEVICES
    from equations import jedec, probe_map
    device = next(d for d in DEVICES if d.name == 'PAL16R8')
    path = work / 'PAL16R8.jed'
    path.write_bytes(jedec(device, probe_map(device, [('X', '!Y')])))
    g = graph(path)
    regs = registers(g)
    assert regs and all(r.get('clock_pin') == 1 and 'cell' not in r for r in regs), regs
    assert package(g) == ({'GND': {10}, 'VCC': {20}}, set()), package(g)
    # The library entries give the unconnected pins of a PLCC, the
    # negative supply of an ECL part and the four supplies of the MAPL144.
    for name, expected in [
            ('GAL22V10V', ({'GND': {14}, 'VCC': {28}}, {1, 8, 15, 22})),
            ('EC16P8', ({'VCC': {6, 19, 24}, 'VEE': {12}}, set())),
            ('MAPL144', ({'GND': {8, 9, 30, 31}, 'VCC': {15, 16, 37, 38}}, {44}))]:
        device = next(d for d in DEVICES if d.name == name)
        path = work / (name + '.jed')
        path.write_bytes(jedec(device, probe_map(device, [('X', '!Y')])))
        assert package(graph(path, '-d', name)) == expected, name
    gal = work / 'g22v10.pld'
    gal.write_text('Name g22v10; Device g22v10;\n'
                   'Pin 1 = clk; Pin 2 = a; Pin 3 = b; Pin 23 = q; Pin 22 = r;\n'
                   'q.d = a & !q; q.ar = b; q.sp = \'b\'0;\n'
                   'r.d = q; r.ar = b; r.sp = \'b\'0;\n')
    subprocess.run([tool('cupl'), '-j', '-u', str(LIBRARY), gal.name], cwd=work, env=ENV,
                   check=True, capture_output=True, timeout=120)
    g = graph(work / 'g22v10.jed')
    regs = {r['id']: r for r in registers(g)}
    assert regs and all(r.get('clock_pin') == 1 for r in regs.values()), regs
    assert sorted(r['feedback'] for r in regs.values()) == [0, 1], regs
    assert package(g) == ({'GND': {12}, 'VCC': {24}}, set()), package(g)
    return 5


def main():
    results = {}
    with tempfile.TemporaryDirectory() as tmp:
        for name, check in [('XC9500', xc9500), ('XC9500 packages', xc9500_packages),
                            ('ispMACH 4000', lc4k), ('ATF150x', atf150x),
                            ('equation CPLDs', equation_families), ('PAL and GAL', pal)]:
            work = Path(tmp) / re.sub(r'\W', '_', name)
            work.mkdir()
            results[name] = check(work)
    print('graph metadata:', ', '.join(f'{k} {v}' for k, v in results.items()))


if __name__ == '__main__':
    main()
