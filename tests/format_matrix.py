#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The source formats of every decoded device, written and checked.

    format_matrix.py BIN_DIR --write doc/format-matrix.md
    format_matrix.py BIN_DIR --check doc/format-matrix.md [--replay sample|all]

The maps are LinCUPL's own test maps: the 80 compatibility probes of
src/sim/pld/tests, a design compiled by cupl for each library family of
jedsim_equations.py, the ATF150x designs of that test, the synthetic
images of the CPLD readback tests, the XC9500 package projections and
the fixed ispMACH 4000 configurations of jed4k_decode.py.
For each map, jedsim --formats decides which writers apply and why the
others refuse. The table in the document is generated from that alone,
so --check fails when a writer starts or stops accepting a device.

With --replay the accepted sources are also checked, the way their cells
say: compiled back by cupl for the same part and proved equivalent by
jedcompare (R), simulated against jedsim with Icarus Verilog or GHDL
(S), or compiled for the virtual device or analyzed (C). E cells have no
reader. --replay all checks every map; --replay sample, which ctest runs,
checks the first map of each family with each set of accepted formats.
A galette source is also assembled by galette (--galette, else the
GALETTE environment variable or the PATH), and proved equivalent the same
way. A check whose tool is missing, or whose proof stops at an unknown
power-up state, is counted and reported but does not fail.
"""
import argparse
import gzip
import json
import os
from pathlib import Path
import random
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT.parent / 'src/sim/pld/tests'))

# Column, jedsim --formats entry, check.
COLUMNS = [
    ('Graph JSON', 'graph-json', 'E'),
    ('CUPL', 'cupl', 'R'),
    ('CUPL portable', 'cupl --profile=portable', 'C'),
    ('PALASM', 'palasm', 'R'),
    ('ABEL', 'abel', 'R'),
    ('ABEL portable', 'abel --profile=portable', 'E'),
    ('galette', 'galette', 'R'),
    ('OPAL', 'opal', 'E'),
    ('AHDL', 'ahdl --profile=portable', 'E'),
    ('PLUSASM', 'plusasm --profile=portable', 'E'),
    ('Verilog', 'verilog', 'S'),
    ('VHDL', 'vhdl', 'S'),
    ('Verilog native', 'verilog --profile=native', 'C'),
    ('VHDL native', 'vhdl --profile=native', 'C'),
]
VIEWS = ('text', 'json')
EXTENSIONS = {'cupl': '.pld', 'palasm': '.pds', 'abel': '.abl', 'galette': '.pld'}


class Tools:
    def __init__(self, bindir, ghdl, galette=None):
        self.bin = bindir
        self.library = bindir.parent / 'share/lincupl/lincupl.dl'
        self.iverilog = shutil.which('iverilog')
        self.vvp = shutil.which('vvp')
        self.ghdl = ghdl or shutil.which('ghdl')
        self.galette = galette or os.environ.get('GALETTE') or shutil.which('galette')
        self.env = dict(os.environ, LINCUPL_SHARE=str(self.library.parent),
                        LINCUPL_FIT150X_MODE='extended')
        self.env.pop('LIBCUPL', None)

    def run(self, tool, *args, cwd=None, code=0, timeout=300):
        exe = self.bin / (tool + ('.exe' if os.name == 'nt' else ''))
        p = subprocess.run([str(exe), *map(str, args)], cwd=cwd, env=self.env,
                           capture_output=True, timeout=timeout)
        if code is not None and p.returncode != code:
            raise RuntimeError(f'{tool} {" ".join(map(str, args))}: {p.returncode}\n'
                               f'{p.stdout.decode(errors="replace")[-1500:]}'
                               f'{p.stderr.decode(errors="replace")[-1500:]}')
        return p


# ---------------------------------------------------------------- maps

def keep(source, folder, name):
    target = folder / (re.sub(r'[^\w.-]', '_', name) + Path(source).suffix)
    shutil.copy(source, target)
    return target


def layouts(folder):
    from devices import DEVICES
    from equations import jedec, probe_map, put_term
    for d in DEVICES:
        bits = probe_map(d, [('X', '!Y')])
        if d.kind == 'T':
            put_term(bits, d.address - d.width, d.width, [], {})
        if d.kind == '6001':
            bits[8218:8222] = [1] * 4
        if d.kind == 'V8':
            bits[64 * d.width + 80] = 1
        path = folder / (d.name + '.jed')
        path.write_bytes(jedec(d, bits))
        yield 'PAL, GAL and MAPL layouts', d.name, path


def library_families(tools, folder):
    import jedsim_equations as je
    work = folder / 'families'
    work.mkdir()
    runner = je.Runner(tools.bin, tools.library, work)
    for device, clock, inputs, y, q in je.FAMILIES:
        for k, body in enumerate(je.family_bodies(device, clock, inputs, y, q)):
            jed = runner.compile(device, body, f'{device}-{k}')
            if jed:
                yield 'Library families', device, keep(jed, folder, device)
                break
    seen = set()
    for k, (device, body) in enumerate(je.ATF):
        jed = runner.compile(device, body, f'atf-{k}')
        if jed and device not in seen:
            seen.add(device)
            yield 'ATF150x', device, keep(jed, folder, device)


def cpld_images(folder):
    import jedsim_classic
    import jedsim_cr2
    import jedsim_flash370
    import jedsim_isplsi
    import jedsim_max5000
    import jedsim_max5lab
    import jedsim_max7000
    import jedsim_max9000
    import jedsim_packages
    import jedsim_xepld
    cwd = os.getcwd()
    os.chdir(folder)
    try:
        Path('ep610.pof').write_bytes(jedsim_classic.image())
        yield 'Altera Classic', 'EP610', folder / 'ep610.pof'
        for family, module, file in [
                ('MAX 5000', jedsim_max5000, 'max.jed'), ('MAX 5000 LAB', jedsim_max5lab, 'lab.pof'),
                ('MAX 7000', jedsim_max7000, 'm7.pof'), ('MAX 9000', jedsim_max9000, 'm9.pof'),
                ('XC7300', jedsim_xepld, 'xe.jed'), ('ispLSI', jedsim_isplsi, 'lsi.jed'),
                ('FLASH370', jedsim_flash370, 'flash.jed'), ('CoolRunner-II', jedsim_cr2, 'cr.jed')]:
            for name, meta in module.images():
                yield family, name, keep(file, folder, name)
        for path, count, meta in jedsim_packages.images():
            yield 'XC9500', path.stem, folder / path
    finally:
        os.chdir(cwd)
    for family, sub in (('XC9500', 'xc9500'), ('XC9500XL', 'xc95xl')):
        for src in sorted((ROOT / sub).glob('regs-*.jed.gz')):
            path = folder / src.name[:-3]
            path.write_bytes(gzip.decompress(src.read_bytes()))
            yield family, path.stem, path


def lc4k_images(tools, folder):
    import jed4k_decode
    for name in ('COMB', 'SEQ', 'ROUTE', 'ZE', 'S144', 'B256', 'X512'):
        config = getattr(jed4k_decode, name)
        if '{' in config:
            continue
        (folder / f'lc4k-{name}.cfg').write_text(config, encoding='utf-8')
        tools.run('jededit', '--config', f'lc4k-{name}.cfg', '-o', f'lc4k-{name}.jed', cwd=folder)
        yield 'ispMACH 4000', config.split()[1], folder / f'lc4k-{name}.jed'


def maps(tools, folder):
    yield from layouts(folder)
    yield from library_families(tools, folder)
    yield from cpld_images(folder)
    yield from lc4k_images(tools, folder)


# -------------------------------------------------------------- formats

def generalize(reason, names):
    """A refusal without the part, file and signals it names."""
    reason = re.sub(r'^E\d{4}: ', '', reason)
    reason = re.sub(r'^Device name not found in file \S+$', 'jed2pld has no layout for the device', reason)
    reason = re.sub(r"^Incorrect QF value for '[^']*'\. Correct value is \d+",
                    'jed2pld reads the header as another device with a different fuse count', reason)
    reason = re.sub(r"^Incorrect QP value for '[^']*'\. Correct value is \d+",
                    'jed2pld reads the header as another device with a different pin count', reason)
    reason = re.sub(r'^The \S+ has no galette output support', 'the device has no galette output support',
                    reason)
    for name in sorted(filter(None, names), key=len, reverse=True):
        reason = re.sub(r'\b(the |The )?%s\b' % re.escape(name), 'the device', reason, flags=re.I)
    # A leading part, signal or catalog name: "p22v10 P12: ...", "lc4032v-tq48: ...".
    reason = re.sub(r'^(the device )?([\w\[\].\-/]+ )?[\w\[\].\-/]*: ', '', reason)
    reason = re.sub(r'encode \d+ positions', 'encode that many positions', reason)
    reason = re.sub(r'\b(P|n|N)\d+\b', 'X', reason)
    reason = re.sub(r'^\w+ requires', 'requires', reason)
    reason = re.sub(r'\s+', ' ', reason)
    return reason.strip().rstrip('.')


def formats(tools, path):
    text = tools.run('jedsim', '--formats', path).stdout.decode()
    result = {}
    for line in text.splitlines():
        entry, verdict, *why = line.split('\t')
        result[entry] = (verdict == 'yes', why[0] if why else '')
    design = json.loads(tools.run('jedsim', '--equations', '--no-names', '--json', path).stdout)
    p = tools.run('jedsim', '--equations', '--no-names', '--format=graph-json', path, code=None)
    graph = json.loads(p.stdout) if p.returncode == 0 else dict(ports=[])
    graph.update(device=design['device'], name=design.get('name', ''))
    return graph, result


# --------------------------------------------------------------- replay

def export(tools, path, entry, cwd):
    name, *profile = entry.split()
    return tools.run('jedsim', '--equations', '--no-names', '--format=' + name, *profile,
                     path, cwd=cwd).stdout


def prove(tools, path, copy, entry, cwd, ignore=()):
    """Prove COPY equivalent to PATH: equal fuses, then jedcompare
    combinationally, then sequentially from power-up, leaving out the pins
    IGNORE."""
    if tools.run('jedinspect', '--diff', copy, '--limit', 0, path, cwd=cwd,
                 code=None).returncode == 0:
        return
    pins = ['-i', ','.join(map(str, ignore))] if ignore else []
    if tools.run('jedcompare', '-u', tools.library, *pins, path, copy, cwd=cwd,
                 code=None).returncode == 0:
        return
    result = tools.run('jedcompare', '-u', tools.library, *pins, '--sequential', path, copy,
                       cwd=cwd, code=None)
    text = (result.stdout + result.stderr).decode(errors='replace')
    if result.returncode == 2 and 'indeterminate in a reachable state' in text:
        return 'proof (power-up state unknown)'
    if result.returncode or 'Equivalent:' not in text:
        raise RuntimeError(f'{entry}: {text[-1500:]}')


def same_part(tools, path, entry, cwd):
    """Compile the source for its part, as jedsim_equations.py does."""
    source = export(tools, path, entry, cwd)
    name = entry.split()[0]
    src = cwd / ('r' + EXTENSIONS[name])
    src.write_bytes(source)
    tools.run('cupl', '-jxm1', '-u', tools.library, src.name, cwd=cwd)
    copy = next(p for p in sorted(cwd.iterdir()) if p.suffix in ('.jed', '.pof'))
    return prove(tools, path, copy, entry, cwd)


def ports(tools, path, cwd):
    graph = json.loads(tools.run('jedsim', '--equations', '--no-names', '--format=graph-json',
                                 path, cwd=cwd).stdout)
    return {p['pin'] for p in graph['ports']}


def assembled(tools, path, entry, cwd):
    """Assemble a GALasm source with galette, if it is installed. In
    simple mode galette makes every macrocell the source does not use a
    constant output, where cupl leaves its pin an input; those pins, which
    the original does not use, are left out of the comparison."""
    if not tools.galette:
        return 'galette'
    work = cwd / 'galette'
    work.mkdir()
    (work / 'r.pld').write_bytes(export(tools, path, entry, work))
    p = subprocess.run([tools.galette, '-c', '-f', '-p', 'r.pld'], cwd=work, capture_output=True,
                       timeout=120)
    if p.returncode or not (work / 'r.jed').exists():
        raise RuntimeError(f'galette: {(p.stdout + p.stderr).decode(errors="replace")[-1500:]}')
    copy = work / 'r.jed'
    unused = sorted(ports(tools, copy, work) - ports(tools, path, work))
    return prove(tools, path, copy, 'galette (assembled by galette)', work, unused)


def compiles(tools, path, entry, cwd):
    source = export(tools, path, entry, cwd)
    if entry.startswith('cupl'):
        (cwd / 'r.pld').write_bytes(source)
        tools.run('cupl', '-a', '-u', tools.library, 'r.pld', cwd=cwd)
    elif entry.startswith('verilog'):
        if not tools.iverilog:
            return 'iverilog'
        (cwd / 'r.v').write_bytes(source)
        subprocess.run([tools.iverilog, '-g2001', '-o', 'r.vvp', 'r.v'], cwd=cwd, check=True,
                       capture_output=True, timeout=120)
    else:
        if not tools.ghdl:
            return 'ghdl'
        (cwd / 'r.vhd').write_bytes(source)
        subprocess.run([tools.ghdl, '-a', '--std=93', 'r.vhd'], cwd=cwd, check=True,
                       capture_output=True, timeout=120)


def stimulus(graph, steps=40):
    """A random walk that changes one input per step, so that no clock
    changes together with the data it samples."""
    rng = random.Random(graph['device'])
    inputs = [p['name'] for p in graph['ports'] if p['read'] and not p['output']]
    vector, vectors = ['0'] * len(inputs), []
    for _ in range(steps if inputs else 0):
        k = rng.randrange(len(inputs))
        vector[k] = '1' if vector[k] == '0' else '0'
        vectors.append(''.join(vector))
    return inputs, vectors


def jedsim_levels(tools, path, inputs, vectors, cwd):
    script = ['step'] + ['set ' + ' '.join(f'{n}={v}' for n, v in zip(inputs, vec)) + ';step'
                         for vec in vectors]
    text = tools.run('jedsim', '--no-names', '-e', ';'.join(script), path, cwd=cwd).stdout.decode()
    rows = []
    for line in text.splitlines():
        out = line.split('| out:')[1] if '| out:' in line else ''
        rows.append(dict(w.split('=') for w in out.split()))
    return rows[1:]


def simulate(tools, path, entry, graph, cwd):
    vhdl = entry == 'vhdl'
    if vhdl and not tools.ghdl:
        return 'ghdl'
    if not vhdl and not (tools.iverilog and tools.vvp):
        return 'iverilog'
    model = export(tools, path, entry, cwd).decode()
    inputs, vectors = stimulus(graph)
    expected = jedsim_levels(tools, path, inputs, vectors, cwd)
    ports = [p['name'] for p in graph['ports']]
    outputs = sorted({k for row in expected for k in row} & set(ports))
    (cwd / 'inputs').write_text('\n'.join(v or '0' for v in vectors) + '\n', encoding='utf-8')
    ni = max(1, len(inputs))
    if not vhdl:
        drive = '\n'.join(f'assign {n} = stim[{i}];' for i, n in enumerate(inputs))
        show = ', '.join(outputs) if outputs else "1'b0"
        (cwd / 'bench.v').write_text(model + f"""
module bench;
wire {', '.join(ports)};
reg [0:{ni - 1}] stim, vectors [0:{len(vectors) - 1}];
integer i;
{drive}
recovered dut({', '.join(f'.{p}({p})' for p in ports)});
initial begin
    $readmemb("inputs", vectors);
    stim = 0;
    #10;
    for (i = 0; i < {len(vectors)}; i = i + 1) begin
        stim = vectors[i];
        #10;
        $display("%b", {{{show}}});
    end
end
endmodule
""", encoding='utf-8')
        subprocess.run([tools.iverilog, '-g2001', '-o', 'bench.vvp', 'bench.v'], cwd=cwd,
                       check=True, capture_output=True, timeout=120)
        lines = subprocess.run([tools.vvp, '-n', 'bench.vvp'], cwd=cwd, check=True,
                               capture_output=True, text=True, timeout=120).stdout.split()
    else:
        drive = '\n'.join(f'{n} <= stim({i});' for i, n in enumerate(inputs, 1))
        report = '\n'.join(f"write(outrow, std_logic'image({p})(2));" for p in outputs) or 'null;'
        (cwd / 'bench.vhd').write_text(model + f"""
library ieee;
use ieee.std_logic_1164.all;
use std.textio.all;
entity bench is end;
architecture test of bench is
    signal {', '.join(ports)} : std_logic;
begin
    dut: entity work.recovered port map({', '.join(f'{p} => {p}' for p in ports)});
    process
        file vectors : text open read_mode is "inputs";
        variable row, outrow : line;
        variable c : character;
        variable stim : std_logic_vector(1 to {ni}) := (others => '0');
    begin
        {drive}
        wait for 10 ns;
        while not endfile(vectors) loop
            readline(vectors, row);
            for i in 1 to {len(inputs)} loop
                read(row, c);
                if c = '1' then stim(i) := '1'; else stim(i) := '0'; end if;
            end loop;
            {drive}
            wait for 10 ns;
            {report}
            writeline(output, outrow);
        end loop;
        wait;
    end process;
end;
""", encoding='utf-8')
        subprocess.run([tools.ghdl, '-a', '--std=93', 'bench.vhd'], cwd=cwd, check=True,
                       capture_output=True, timeout=120)
        lines = subprocess.run([tools.ghdl, '--elab-run', '--std=93', 'bench'], cwd=cwd,
                               check=True, capture_output=True, text=True,
                               timeout=120).stdout.split()
    if not outputs:
        return None
    if len(lines) != len(expected):
        raise RuntimeError(f'{entry}: {len(lines)} lines for {len(expected)} steps')
    # jedsim shows an undriven pad as Z; the model gives the level of its
    # pull-up, pull-down or bus keeper.
    held = {p['name'] for p in graph['ports'] if p.get('termination')}
    for step, (row, got) in enumerate(zip(expected, lines)):
        for name, level in zip(outputs, got.upper()):
            want = row.get(name)
            if want == 'Z' and name in held:
                continue
            if want in ('H', 'L', 'Z') and {'H': '1', 'L': '0', 'Z': 'Z'}[want] != level:
                raise RuntimeError(f'{entry}: step {step + 1} {name} is {level}, jedsim {want}')
    return None


def replay(tools, path, graph, entry, check, work):
    cwd = Path(tempfile.mkdtemp(dir=work))
    if check == 'R':
        return same_part(tools, path, entry, cwd) or \
            (assembled(tools, path, entry, cwd) if entry == 'galette' else None)
    if check == 'C':
        return compiles(tools, path, entry, cwd)
    if check == 'S':
        return simulate(tools, path, entry, graph, cwd)
    return None


# ------------------------------------------------------------- document

HEADER = """# Source formats per device

Generated by `tests/format_matrix.py`; the `format_matrix` test fails
when this page and the writers disagree. Regenerate it with

```sh
python3 tests/format_matrix.py build/bin --write doc/format-matrix.md
```

Each row is one of LinCUPL's own test maps, decoded once by jedsim. Every
writer runs on that same decoded design, the way `jedsim --formats FILE`
reports it. The text and JSON equation views apply to every row.

| Cell | Meaning |
| --- | --- |
| R | The source is compiled again by `cupl` for the same part, and `jedcompare` proves the new map equivalent to the original. A galette source is also assembled by galette (the program the `GALETTE` environment variable or the `PATH` names), and its map is proved equivalent too, leaving out the pins the original does not use: galette makes an unused macrocell of a GAL16V8 or GAL20V8 in simple mode a constant output |
| S | The model is simulated with Icarus Verilog or GHDL on random inputs and agrees with `jedsim` on every output level |
| C | The source compiles for the virtual device, or the HDL analyzes |
| E | The source is written; LinCUPL has no reader to check it |
| – n | The writer refuses the design for reason n below and writes nothing |

The R, S and C checks run with `format_matrix.py --replay`. A writer that
cannot express a construct of the design refuses it with the reason given
below, rather than writing a source with different behavior.

## What portable output leaves out

Same-device sources (CUPL, PALASM, ABEL, galette) keep the part, the pin
numbers and the device options that their language can state. The
portable profiles (ABEL, AHDL, PLUSASM, virtual CUPL, Verilog and VHDL)
describe logic only:

- **Placement.** Package pin numbers survive as names or comments, not as
  locks. Macrocell, block and node placement, product term steering,
  feedback paths and the routing of global clocks, enables and resets
  are not written; a fitter chooses them again.
- **Electrical options.** Slew rate, open drain, bus hold, pull-up and
  pull-down, low power, input thresholds, JTAG and security bits are
  dropped. Open drain and termination appear in the HDL models only as
  driven levels, not as pad options.
- **Identity.** The user electronic signature, checksum and the
  programming file's fuse layout are not carried.
- **Timing.** The HDL models are functional. Register clocks keep their
  edge and asynchronous controls their priority, but no delay or
  power-up timing is implied.

The native HDL profile for XC9500 and the `--project` bundles carry pin
locks and the options listed in [the JEDEC tool guide](jed-tools.md).
"""


def table(rows):
    reasons = []
    lines = []
    for family in dict.fromkeys(r['family'] for r in rows):
        lines += ['', f'## {family}', '',
                  '| Device | ' + ' | '.join(c[0] for c in COLUMNS) + ' |',
                  '| --- |' + ' :---: |' * len(COLUMNS)]
        for r in (r for r in rows if r['family'] == family):
            cells = []
            for name, entry, check in COLUMNS:
                ok, why = r['formats'].get(entry, (False, 'not offered'))
                if ok:
                    cells.append(check)
                else:
                    why = generalize(why, (r['device'], r['part'], r['name']))
                    if why not in reasons:
                        reasons.append(why)
                    cells.append(f'– {reasons.index(why) + 1}')
            label = r['name'] if r['name'].lower() == r['device'].lower() else \
                f"{r['name']} ({r['device']})"
            lines.append(f'| {label} | ' + ' | '.join(cells) + ' |')
    lines += ['', '## Reasons for refusal', '']
    lines += [f'{i}. {why}' for i, why in enumerate(reasons, 1)]
    return HEADER + '\n'.join(lines) + '\n'


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('bindir', type=Path)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument('--write', type=Path)
    group.add_argument('--check', type=Path)
    parser.add_argument('--replay', choices=('sample', 'all'),
                        help='check the sources of one map per family and set of accepted '
                             'formats, or of every map')
    parser.add_argument('--ghdl')
    parser.add_argument('--galette')
    parser.add_argument('--only', help='replay only the maps whose name matches this pattern')
    args = parser.parse_args()
    tools = Tools(args.bindir.resolve(), args.ghdl, args.galette)
    rows, failures, skipped, checked, replayed = [], [], {}, 0, set()
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        for family, name, path in maps(tools, folder):
            graph, offered = formats(tools, path)
            for view in VIEWS:
                if not offered.get(view, (False,))[0]:
                    failures.append(f'{name}: {view} refused: {offered.get(view)}')
            row = dict(family=family, name=name, device=graph['device'], part=graph['name'],
                       formats=offered)
            if any(r['family'] == family and r['device'] == row['device'] and
                   r['formats'] == offered for r in rows):
                continue
            rows.append(row)
            accepted = (family, tuple(sorted(e for e, (ok, _) in offered.items() if ok)))
            if not args.replay or (args.only and not re.search(args.only, name)) or \
                    (args.replay == 'sample' and accepted in replayed):
                continue
            replayed.add(accepted)
            for column, entry, check in COLUMNS:
                if not offered.get(entry, (False,))[0] or check == 'E':
                    continue
                try:
                    missing = replay(tools, path, graph, entry, check, folder)
                except (RuntimeError, subprocess.SubprocessError, StopIteration) as error:
                    failures.append(f'{name} {column}: {error}')
                    print('FAIL', name, column, str(error)[:600], flush=True)
                    continue
                if missing:
                    skipped[missing] = skipped.get(missing, 0) + 1
                else:
                    checked += 1
    text = table(rows)
    # The page is UTF-8 with LF line ends on every platform; the Windows
    # default code page would read its dashes as other characters.
    if args.write:
        args.write.write_text(text, encoding='utf-8', newline='\n')
    elif args.check.read_text(encoding='utf-8') != text:
        import difflib
        sys.stdout.writelines(difflib.unified_diff(
            args.check.read_text(encoding='utf-8').splitlines(True), text.splitlines(True),
            str(args.check), 'generated'))
        failures.append(f'{args.check} is out of date; regenerate it with --write')
    print(f'{len(rows)} maps, {checked} sources checked, not checked for lack of '
          f'{skipped or "nothing"}, {len(failures)} failures')
    for f in failures:
        print('FAIL', f)
    return int(bool(failures))


if __name__ == '__main__':
    sys.exit(main())
