# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, LinCUPL team
"""Decode XC9500XL fuse maps made by the Xilinx fitter and check them.

tests/xc95xl holds small Verilog designs (*.v) and, per design and part,
the fuse map the Xilinx ISE 14.7 fitter (cpldfit) made of it (*.jed.gz,
the unchanged .jed compressed) and a description (*.json): the part, the
pin constraints and fitter options used, the pin of every port, and a
vector sequence with the outputs Icarus Verilog computed for the design.
tests/xc9500 holds the same for the 5 V XC9500, which is decoded and
checked the same way.
Each step of the sequence changes a single input, so that no step
depends on the order of simultaneous changes; a bidirectional port is
driven ('0', '1') or left to the device ('-').

The test replays every sequence on the fuse map with jedsim and requires
the outputs of the Verilog design. It also reads the equations back
(--equations, also as JSON, evaluated for the combinational design),
selects the package by name when the map does not name its part, runs
csim -f on vectors with an expected level that is wrong and requires
the mismatch, and compares maps with jedcompare, including one with a
product term fuse changed. Finally cupl compiles a design for every
XC9500XL catalog entry and writes the PLA file for the fitter, and the
device tables are generated again from their databases and compared.

The XC9500 maps cover the wired AND of the interconnect (an internal
three-state bus), local feedback, the global clocks and output enables
with their inversions, the output enables of the pads, the input buffer
fuses of the XC95288 and the fuse count the XC95216 shares with the
XC95288XL.
"""
import gzip
import itertools
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
DATA = ROOT / 'xc95xl'
DATA5 = ROOT / 'xc9500'


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    library = bindir.parent / 'share/lincupl/lincupl.dl'
    env = dict(os.environ, LIBCUPL=str(library))
    checks = 0

    def run(tool, args, cwd, stdin=None, expected=0):
        nonlocal checks
        checks += 1
        p = subprocess.run([str(bindir / (tool + suffix)), *args], cwd=cwd, env=env,
                           input=stdin, capture_output=True, text=True, timeout=300)
        text = p.stdout + p.stderr
        assert expected is None or p.returncode == expected, (tool, args, p.returncode, text[-3000:])
        return text

    fixtures = sorted(DATA.glob('*.json'))
    assert len(fixtures) >= 25, fixtures
    fixtures5 = sorted(DATA5.glob('*.json'))
    assert len(fixtures5) >= 30, fixtures5
    fixtures += fixtures5
    with tempfile.TemporaryDirectory(prefix='xc95xl ') as temp:
        root = Path(temp)
        maps = {}
        for path in fixtures:
            meta = json.loads(path.read_text())
            name = path.stem
            jed = root / f'{name}.jed'
            jed.write_bytes(gzip.decompress((path.parent / f'{name}.jed.gz').read_bytes()))
            maps[name] = (jed, meta)
            ports = meta['inputs'] + meta['bidir']
            script = []
            for step in meta['steps']:
                sets = [f"P{meta['pins'][p]}={'Z' if v == '-' else v}" for p, v in zip(ports, step)]
                script += ['set ' + ' '.join(sets), 'step']
            text = run('jedsim', ['--no-names', jed.name], root, '\n'.join(script) + '\n')
            lines = [dict(item.split('=', 1) for item in m.group(1).split() if '=' in item)
                     for m in re.finditer(r'^#\d+\s+in:.*\| out:(.*)$', text, re.M)]
            assert len(lines) == len(meta['steps']), (name, len(lines))
            for i, (step, expect, got) in enumerate(zip(meta['steps'], meta['expect'], lines)):
                driven = dict(zip(meta['bidir'], step[len(meta['inputs']):]))
                for port, level in zip(meta['outputs'], expect):
                    if driven.get(port, '-') != '-':
                        continue   # the testbench drives the pin
                    pin = f"P{meta['pins'][port]}"
                    assert got.get(pin) == level, (name, i, port, pin, level, got.get(pin), step)
            equations = run('jedsim', ['--equations', '--no-names', jed.name], root)
            assert f'Device   {meta["part"].split("-")[0]}' in equations, (name, equations[:200])
            print(f'{name}: {len(meta["steps"])} steps match the Verilog design', flush=True)

        check_equations(run, root, *maps['comb-xc95144xltq100'])
        check_equations(run, root, *maps['comb-xc9572pc84'])
        check_package_choice(run, root, *maps['setreset-xc95144xltq144'])
        check_shared_fuse_count(run, root, *maps['oe-xc95216hq208'])
        check_csim(run, root, *maps['oe-xc95144xltq100'])
        check_compare(run, root, maps)
        check_compare5(run, root, maps)
        check_cupl(run, root, env)
        tables = root / 'xc95_tables.c'
        subprocess.run([sys.executable, str(ROOT.parent / 'tools/xc95_tables.py'),
                        str(ROOT.parent / 'third_party/prjcombine/xc9500xl.txt'),
                        str(ROOT.parent / 'third_party/prjcombine/xc9500.txt'),
                        '-o', str(tables)], check=True, timeout=120)
        reference = ROOT.parent / 'src/xc95fit/xc95_tables.c'
        # Git may check out CRLF on Windows; the generator always writes LF.
        assert tables.read_text(encoding='utf-8') == reference.read_text(encoding='utf-8'), \
            'generated XC9500XL/XC9500 tables differ from checked-in source'
    print(f'PASS: {len(fixtures)} XC9500XL and XC9500 fuse maps, {checks} runs')


def comb_model(a, b, c, d, e):
    return {'y0': (a & b) | (1 - c), 'y1': a ^ b ^ c ^ d ^ e, 'y2': 1 - (a | b | c), 'y3': a,
            'y4': (a & b & c) | (d & e) | (a & (1 - d)) | ((1 - b) & (1 - e) & c),
            'y5': 1, 'y6': 0, 'y7': 1 - a}


def check_equations(run, root, jed, meta):
    """The equations as JSON describe the combinational design."""
    data = json.loads(run('jedsim', ['--equations', '--json', '--no-names', jed.name], root))
    pin_of = {f'P{pin}': port for port, pin in meta['pins'].items()}
    for values in itertools.product((0, 1), repeat=5):
        levels = {f"P{meta['pins'][p]}": v for p, v in zip('abcde', values)}
        expect = comb_model(*values)
        seen = set()
        for eq in data['equations']:
            assert eq['ext'] == '', eq
            sums = []
            for group in eq['groups']:
                total = 0
                for product in group:
                    term = 1
                    for literal in product['literals']:
                        negated = literal.startswith('!')
                        term &= levels[literal.lstrip('!')] ^ negated
                    total |= term
                sums.append(total)
            value = sums[0] ^ sums[1] if eq['xor'] else sums[0]
            value ^= eq['negated']
            port = pin_of[eq['signal']]
            assert value == expect[port], (port, values, eq)
            seen.add(port)
        assert seen == set(expect), seen


def check_package_choice(run, root, jed, meta):
    """Without its part note a 144-pin map needs the package: TQ144 or CS144."""
    text = jed.read_text()
    bare = root / 'bare144.jed'
    bare.write_text(re.sub(r'N DEVICE [^*]*\*\s*', '', text))
    out = run('jedsim', ['--no-names', '-e', 'step', bare.name], root, expected=2)
    assert 'ambiguous' in out, out
    named = run('jedsim', ['--no-names', '-d', 'xc95144xltq144', '-e', 'step', bare.name], root)
    original = run('jedsim', ['--no-names', '-e', 'step', jed.name], root)
    assert named.splitlines()[-1] == original.splitlines()[-1], (named, original)
    out = run('jedsim', ['--no-names', '-d', 'xc9536xlvq44', '-e', 'step', bare.name], root,
              expected=2)
    assert 'disagrees' in out, out


def check_shared_fuse_count(run, root, jed, meta):
    """The XC95216 has the fuse count of the XC95288XL: without its part
    note a 208-pin map is ambiguous (XC95216 HQ208 or XC95288XL PQ208)."""
    text = jed.read_text()
    bare = root / 'bare186624.jed'
    bare.write_text(re.sub(r'N DEVICE [^*]*\*\s*', '', text))
    out = run('jedsim', ['--no-names', '-e', 'step', bare.name], root, expected=2)
    assert 'ambiguous' in out, out
    named = run('jedsim', ['--no-names', '-d', 'xc95216hq208', '-e', 'step', bare.name], root)
    original = run('jedsim', ['--no-names', '-e', 'step', jed.name], root)
    assert named.splitlines()[-1] == original.splitlines()[-1], (named, original)
    out = run('jedsim', ['--no-names', '-d', 'xc95288hq208', '-e', 'step', bare.name], root,
              expected=2)
    assert 'disagrees' in out, out


def check_csim(run, root, jed, meta):
    """csim -f simulates the map; a wrong expected level is reported."""
    work = root / 'csim'
    work.mkdir()
    (work / 'test.jed').write_bytes(jed.read_bytes())
    order = [f"P{meta['pins'][p]}" for p in meta['inputs'] + meta['outputs']]
    vectors = []
    for step, expect in zip(meta['steps'], meta['expect']):
        driven = dict(zip(meta['bidir'], step[len(meta['inputs']):]))
        outs = ''.join(driven[p] if driven.get(p, '-') != '-' else level
                       for p, level in zip(meta['outputs'], expect))
        vectors.append(step[:len(meta['inputs'])] + outs)
    header = ''.join(f'{k} x;\n' for k in ('Name', 'Partno', 'Date', 'Revision', 'Designer',
                                          'Company', 'Assembly', 'Location'))

    def write(rows):
        (work / 'test.si').write_text(header + 'Device xc95144xltq100;\n\nORDER: ' +
                                      ', '.join(order) + ';\n\nVECTORS:\n' + '\n'.join(rows) + '\n')
    write(vectors)
    out = run('csim', ['-fl', 'test'], work)
    assert 'expected' not in out, out
    # A wrong expected level on a driven output.
    column = len(meta['inputs']) + meta['outputs'].index('y4')
    index = next(i for i, e in enumerate(meta['expect']) if e[meta['outputs'].index('y4')] in 'HL')
    wrong = list(vectors)
    row = list(wrong[index])
    row[column] = 'L' if row[column] == 'H' else 'H'
    wrong[index] = ''.join(row)
    write(wrong)
    out = run('csim', ['-fl', 'test'], work, expected=1)
    assert f"user expected ({row[column]}) for P{meta['pins']['y4']}" in out, out


def check_compare(run, root, maps):
    """jedcompare: maps equal themselves; a changed product term differs."""
    for name in ('comb-xc95144xltq100', 'regs-xc95144xltq100', 'clocks-xc95144xltq100',
                 'setreset-xc95144xltq100', 'ce-xc95144xltq100', 'buried-xc95144xltq100',
                 'wide-xc9536xlvq44', 'regs-xc9536xlvq44'):
        jed, meta = maps[name]
        design = name.split('-')[0]
        options = [] if design in ('comb', 'wide') else ['--sequential']
        if len(meta['inputs']) > 16:
            options += ['--max-inputs', str(len(meta['inputs']))]
        out = run('jedcompare', [*options, jed.name, jed.name], root)
        assert 'Equivalent' in out, (name, out)
    jed, meta = maps['comb-xc95144xltq100']
    # Clear programmed product term input fuses (bits 0-5 of a column) in
    # turn: each removes one literal from a product term.
    fuses = parse_fuses(jed.read_text())
    row_bits = 108 * 8
    candidates = [i for i, value in enumerate(fuses)
                  if value and (i % row_bits >= 72 * 8 or i % 8 < 6)]
    assert candidates
    changed = root / 'changed.jed'
    for target in candidates[:4]:
        mutated = list(fuses)
        mutated[target] = 0
        changed.write_text('\x02*QF%d*QP100*F0*L0 %s*\x030000' %
                           (len(mutated), ''.join(map(str, mutated))))
        out = run('jedcompare', ['-d', 'xc95144xltq100', jed.name, changed.name], root,
                  expected=None)
        if 'Not equivalent' in out:
            return
    raise AssertionError('no product term change was detected')


def check_compare5(run, root, maps):
    """jedcompare on XC9500 maps: maps equal themselves; a changed product
    term input or wired-AND fuse differs."""
    for name in ('comb-xc9572pc84', 'regs-xc95108pc84', 'clocks-xc9572pq100', 'setreset-xc9572pc84',
                 'ce-xc9572pc84', 'buried-xc9572pq100', 'fbk-xc95108pc84-localfbk', 'bus-xc9536pc44',
                 'fbk-xc95288hq208'):
        jed, meta = maps[name]
        design = name.split('-')[0]
        options = [] if design in ('comb', 'bus') else ['--sequential']
        if len(meta['inputs']) > 16:
            options += ['--max-inputs', str(len(meta['inputs']))]
        out = run('jedcompare', [*options, jed.name, jed.name], root)
        assert 'Equivalent' in out, (name, out)
    for name, rows in (('comb-xc9572pc84', 72), ('bus-xc9536pc44', 72)):
        jed, meta = maps[name]
        fuses = parse_fuses(jed.read_text())
        # per block 72 rows of 108 fuses and 18 rows of 36 per block
        blocks = next(n for n in range(1, 17) if n * (rows * 108 + n * 18 * 36) == len(fuses))
        block = len(fuses) // blocks
        # a product term input fuse that is set (bits 0-5 of a column)
        # leaves its term; a set wired-AND fuse of an input that selects
        # the interconnect drops a macrocell from the AND
        def kind(i):
            k = i % block
            if k >= rows * 108:
                # block input 0 (column 0, bit 0 of a row of the area),
                # the bus of bus-xc9536pc44
                return 'uim' if (k - rows * 108) % 36 == 0 else None
            k %= 108
            return 'pt' if (k < 72 and k % 8 < 6) or k >= 72 else None
        wanted = 'uim' if name.startswith('bus') else 'pt'
        candidates = [i for i, v in enumerate(fuses) if v and kind(i) == wanted and
                      fuses[i - i % block + 67 * 108 + 6] == 0]   # the block is enabled
        assert candidates, name
        changed = root / 'changed5.jed'
        part = re.search(r'N DEVICE ([^*]*)\*', jed.read_text()).group(1).lower()
        for target in candidates[:200]:
            mutated = list(fuses)
            mutated[target] = 0
            changed.write_text('\x02*QF%d*QP%d*F0*L0 %s*\x030000' %
                               (len(mutated), int(part.split('-')[-1][2:]), ''.join(map(str, mutated))))
            out = run('jedcompare', ['-d', part.split('-')[0] + part.split('-')[-1], jed.name,
                                     changed.name], root, expected=None)
            if 'Not equivalent' in out:
                break
        else:
            raise AssertionError(f'{name}: no {wanted} fuse change was detected')


# Catalog entry: package pin count, two input pins, an output pin and a
# global clock pin.
ENTRIES = {
    'xc9536xlpc44': (44, 1, 3, 2, 5), 'xc9536xlvq44': (44, 2, 3, 40, 43),
    'xc9536xlvq64': (64, 5, 6, 2, 15), 'xc9572xlpc44': (44, 1, 3, 2, 5),
    'xc9572xlvq44': (44, 2, 3, 40, 43), 'xc9572xlvq64': (64, 1, 4, 2, 15),
    'xc9572xltq100': (100, 1, 3, 6, 22), 'xc95144xltq100': (100, 1, 2, 6, 22),
    'xc95144xltq144': (144, 2, 3, 9, 30), 'xc95288xltq144': (144, 2, 3, 9, 30),
    'xc95288xlpq208': (208, 3, 5, 4, 44),
}


def check_cupl(run, root, env):
    """cupl compiles registered, combinational and buried logic for the fitter."""
    for device, (pins, a, b, pin, clock) in ENTRIES.items():
        work = root / device
        work.mkdir()
        (work / 'test.pld').write_text(
            f'Name test; Device {device};\n'
            f'pin {clock} = clk; pin {pin} = q; pin [{a}, {b}] = [a, b];\n'
            f'node n;\n'
            f'n.d = !n; n.ck = clk;\n'
            f'q.d = a $ b $ n; q.ck = clk;\n')
        out = run('cupl', ['-bam1', 'test.pld'], work)
        assert 'Error Code = 0' in out, (device, out)
        pla = (work / 'test.pla').read_text()
        assert f'#$ DEVICE  {device}' in pla, (device, pla)
        assert f'q+:{pin}' in pla and f'n+:{pins + 1}' in pla, (device, pla)


def parse_fuses(text):
    count = int(re.search(r'QF(\d+)', text).group(1))
    fuses = [0] * count
    for m in re.finditer(r'L(\d+)\s+([01\s]+)\*', text):
        position = int(m.group(1))
        for ch in m.group(2):
            if ch in '01':
                fuses[position] = int(ch)
                position += 1
    return fuses


if __name__ == '__main__':
    main()
