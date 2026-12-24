#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""-str Verilog_sim sdf (timing_netlist): the Verilog netlist (.vo) and
SDF file (.sdo) of the ATF150x fitters.

Each design is compiled through cupl, and the fitter is run again on the
.tt2 file without the option, with it and with its alias.  The designs
cover combinational logic with active-low outputs and Verilog keywords
as names (the design itself is named reg), registers on global and
product-term clocks with clock enable, reset and preset, a buried T
counter, product-term and global output enables, foldback and cascaded
terms, latches, the extended mode and a BE part with true T registers and
two bank supplies.  The checks:

  - the option changes no other output: the JEDEC, .pin, .io and .tt3
    files are byte-identical, and the .fit report differs only in the
    command line and the lines that echo the option;
  - the SDF delays along every path of the netlist add up to the delays
    the path delay report prints for the outputs (tPD, tCO, tAO, tOE and
    tOD of each output);
  - with Icarus Verilog: the netlist and the cell library simulate like
    the fitted JEDEC file.  jedsim steps the fuse map with random input
    vectors, the netlist gets the same vectors, and every output level
    (H, L, Z) must agree after every step.  One design is simulated with
    the SDF file annotated, from the testbench and with
    FUSECRAFT_SDF_ANNOTATE, and the delays of its outputs are measured
    against the report;
  - the values of the option, the legacy property, Vhdl_sim and Out_Edif
    (still unsupported) and the ATF1508BE (no timing table: no SDF file).

Without iverilog on PATH the simulations are skipped with a message.

    fit150x_verilog.py BIN_DIR
"""
import difflib
import os
from pathlib import Path
import random
import re
import shutil
import subprocess
import sys
import tempfile

# the cell library as the build stages it (main)
CELLS = None

# name, cupl device, mode, fitter -dev, data inputs, clock inputs, body
# (clock inputs change in steps of their own, so that no data input and
# no clock edge change at the same time)
DESIGNS = [
    # combinational, active-low and XOR outputs, a design named with a
    # Verilog keyword and signals named with keywords
    ('reg', 'f1502plcc44', 'legacy', 'P1502C44', ['a', 'b', 'c', 'wire'], [], """\
pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = wire;
pin 16 = y; pin 17 = !yn; pin 18 = begin; pin 19 = x;
y = a & b # !c & wire;
yn = a & c;
begin = a $ b $ c;
x = !(a # b);
"""),
    # registers: global clock with global clear, product-term clock with a
    # clock enable, asynchronous preset, a buried T counter
    ('regs', 'f1504plcc44', 'legacy', 'P1504C44', ['a', 'b', 'c', 'en', 'rst'], ['clk', 'pck'], """\
pin 43 = clk; pin 1 = rst;
pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = en; pin 9 = pck;
pin 16 = q; pin 17 = w; pin 18 = y; pin 19 = p;
pinnode = [n0..2];
q.d = a # c; q.ck = clk; q.ar = rst;
w.d = b $ a; w.ck = pck & c;
p.d = a & b; p.ck = clk; p.ce = en; p.ap = c & !b;
n0.t = en; n1.t = en & n0; n2.t = en & n0 & n1;
[n0..2].ck = clk; [n0..2].ar = rst;
y = n2 & n1 # n0 & a;
"""),
    # output enables: product term and global, checked for Z
    ('oe', 'f1502plcc44', 'legacy', 'P1502C44', ['a', 'b', 'c', 'en', 'oe'], [], """\
pin 2 = oe;
pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = en;
pin 16 = z; pin 17 = y; pin 18 = v; pin 19 = !w;
z = a $ c; z.oe = en & b;
y = a & b; y.oe = oe;
v = b # c; v.oe = c & en;
w = a & !c;
"""),
    # foldback terms and cascaded product terms
    ('fold', 'f1502plcc44', 'legacy', 'P1502C44', ['a', 'b', 'c', 'd', 'e', 'f', 'g', 'h'], [], """\
property atmel {cascade_logic = on};
pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = d; pin 9 = e; pin 11 = f; pin 12 = g; pin 14 = h;
pin 16 = y; pin 17 = z; pin 18 = s;
node n1; node n2;
n1 = a # b # c;
n2 = d # e # f;
y = n1 & n2 & g;
z = n1 & h # n2 & !h;
s = a&b # c&d # e&f # g&h # a&c # b&d # e&g # f&h # a&!h # !b&g;
"""),
    # latches
    ('latch', 'f1502plcc44', 'legacy', 'P1502C44', ['a', 'b'], ['le'], """\
pin 4 = a; pin 5 = b; pin 6 = le;
pin 16 = l; pin 17 = y;
l.l = a & b; l.le = le;
y = l # a;
"""),
    # the extended mode, an ATF1508 with a 2-bit counter on product-term
    # clock and a bidirectional pin read back
    ('ext', 'f1508plcc84', 'extended', 'P1508C84', ['a', 'b', 'c'], ['clk'], """\
pin 83 = clk;
pin 4 = a; pin 5 = b; pin 6 = c;
pin 15 = y; pin 16 = q0; pin 17 = q1; pin 18 = r;
y = a & !b;
q0.d = !q0 & c; q1.d = (q1 $ q0) & c; [q0, q1].ck = clk;
r = y & c # q1;
"""),
    # a BE part: true T registers, the two I/O banks at different supplies
    ('be', 'f1504isptqfp44', 'extended', 'P1504T44', ['a', 'b', 'en'], ['clk'], """\
property atmel {tech = ATF1504BE};
property atmel {voltage_level_A = 3.3};
property atmel {voltage_level_B = 1.8};
property atmel {output_fast = q0};
pin 37 = clk;
pin 42 = a; pin 43 = b; pin 44 = en;
pin 10 = q0; pin 11 = q1; pin 27 = q2; pin 28 = y;
q0.t = en; q1.t = en & q0; q2.t = en & q0 & q1;
[q0..2].ck = clk;
y = a & b # q2;
"""),
]

# the lines of the report that echo the option (extended mode)
OPTION_LINES = ('Verilog_sim', 'Time_file')


class Run:
    def __init__(self, bindir, root):
        self.bindir = bindir
        self.root = root
        self.suffix = '.exe' if os.name == 'nt' else ''
        self.library = bindir.parent / 'share/fusecraft/fusecraft.dl'
        self.count = 0

    def env(self, mode):
        e = dict(os.environ, FUSECRAFT_SHARE=str(self.library.parent), FUSECRAFT_FIT150X_MODE=mode,
                 SOURCE_DATE_EPOCH='1700000000', TZ='UTC')
        for key in ('LIBCUPL', 'FUSECRAFT_FITTERS'):
            e.pop(key, None)
        return e

    def cupl(self, name, device, mode, body, extra=''):
        work = self.root / f'{self.count}-{name}'
        self.count += 1
        work.mkdir()
        text = f'Name {name}; Device {device};\nproperty atmel {{timing_report = on}};\n' + extra + body
        (work / f'{name}.pld').write_text(text)
        p = subprocess.run([str(self.bindir / ('cupl' + self.suffix)), '-j', '-u', str(self.library),
                            f'{name}.pld'], cwd=work, env=self.env(mode), capture_output=True, text=True,
                           timeout=120)
        out = p.stdout + p.stderr
        assert p.returncode == 0 and 'Design fits successfully' in out, (name, out)
        self.output = out
        return work

    def fitter(self, src, name, mode, dev, *extra):
        """the fitter on src/<name>.tt2 in a directory of its own"""
        work = self.root / f'{self.count}-{name}-fit'
        self.count += 1
        work.mkdir()
        shutil.copy2(src / f'{name}.tt2', work / f'{name}.tt2')
        family = dev[1:5]
        p = subprocess.run([str(self.bindir / f'fit{family}{self.suffix}'), '-i', f'{name}.tt2', '-CUPL',
                            '-dev', dev, '-JTAG', 'OFF', *extra], cwd=work, env=self.env(mode),
                           capture_output=True, text=True, timeout=120)
        out = p.stdout + p.stderr
        assert 'runtime error:' not in out and 'Sanitizer' not in out, out
        return work, p.returncode, out


def check(cond, what):
    if not cond:
        raise AssertionError(what)


# ---------------------------------------------------------------------
# The report
# ---------------------------------------------------------------------

def report_outputs(fit):
    text = fit.read_text()
    start = text.index('\n\n** Path Delays **\n')
    end = text.index('\nCreating pla file', start)
    rows, part = {}, False
    for line in text[start:end].splitlines():
        if line == 'Outputs':
            part = True
            continue
        if not line.strip():
            part = False
            continue
        if part and not line.startswith('Pin '):
            f = line.split(None, 12)
            rows[f[1]] = dict(pin=f[0], tPD=f[4], tCO=f[6], tAO=f[8], tOE=f[10], tOD=f[11])
    return rows


def value(v):
    return None if v == '-' else float(v.rstrip('+~'))


# ---------------------------------------------------------------------
# The netlist and SDF file as a delay graph
# ---------------------------------------------------------------------

def unescape(name):
    return name[1:].rstrip() if name.startswith('\\') else name


IDENT = r'(?:\\\S+\s|[A-Za-z_][A-Za-z0-9_$]*)'


def parse_netlist(text):
    """ports {name: dir}, instances [(cell, name, {port: [nets]})]"""
    ports = {}
    for m in re.finditer(r'^\s*(input|output|inout)\s+(' + IDENT + r')\s*;', text, re.M):
        ports[unescape(m.group(2))] = m.group(1)
    insts = []
    for m in re.finditer(r'^\s*(atf150x_\w+)\s*(?:#\(.*?\)\s*)?(' + IDENT + r')\s*\((.*)\);\s*$', text, re.M):
        conns = {}
        for c in re.finditer(r'\.(\w+)\((\{[^}]*\}|[^()]*)\)', m.group(3)):
            expr = c.group(2).strip()
            if expr.startswith('{'):
                nets = [unescape(n.strip() + ' ') if n.strip().startswith('\\') else n.strip()
                        for n in re.findall(r'\\\S+\s|[^,{}\s]+', expr[1:-1])]
            else:
                nets = [unescape(expr + ' ') if expr.startswith('\\') else expr]
            conns[c.group(1)] = nets
        insts.append((m.group(1), m.group(2), conns))
    for m in re.finditer(r'^\s*or\s+(\S+)\s*\(([^,]+),\s*([^,]+),\s*([^)]+)\);', text, re.M):
        insts.append(('or', m.group(1), {'o': [m.group(2).strip()], 'a': [m.group(3).strip()],
                                         'b': [m.group(4).strip()]}))
    return ports, insts


def parse_sdf(text):
    """{instance: [(from, to, [first value of each triple])]}"""
    cells = {}
    for m in re.finditer(r'\(INSTANCE ([^)]*)\)(.*?)(?=\(CELL |\Z)', text, re.S):
        inst = m.group(1).replace('\\$', '$')
        paths = []
        for p in re.finditer(r'\(IOPATH (\(posedge \w+\)|\(negedge \w+\)|\w+) (\w+)((?: \([^()]*\))+)\)',
                             m.group(2)):
            src = re.sub(r'\((?:pos|neg)edge (\w+)\)', r'\1', p.group(1))
            vals = [float(t.split(':')[0]) for t in re.findall(r'\(([^()]*)\)', p.group(3))]
            paths.append((src, p.group(2), vals))
        cells[inst] = paths
    return cells


COMB, CLK, ASYNC = 0, 1, 2


def path_delays(vo, sdo):
    """for each output port: the latest arrival of each class (tPD, tCO,
    tAO) at the pin and of the output enable, from the SDF delays"""
    ports, insts = parse_netlist(vo)
    sdf = parse_sdf(sdo)
    edges = {}      # net -> [(source net, delay, class map)]
    obufs = {}
    for cell, name, conns in insts:
        if cell == 'or':
            for src in conns['a'] + conns['b']:
                edges.setdefault(conns['o'][0], []).append((src, 0.0, 'same'))
            continue
        if cell == 'atf150x_obuf':
            # a pin the design reads back: its level arrives through the
            # output buffer
            obufs[conns['pad'][0]] = (name, conns)
            od = [v for src, dst, v in sdf.get(name, []) if src == 'i'][0][0]
            edges.setdefault(conns['pad'][0], []).append((conns['i'][0], od, 'same'))
            continue
        for src_port, dst_port, vals in sdf.get(name, []):
            kind = 'same'
            if cell in ('atf150x_dff', 'atf150x_tff') and src_port == 'clk':
                kind = 'clock'
            elif cell == 'atf150x_latch' and src_port == 'g':
                kind = 'clock'
            elif cell.startswith('atf150x_') and cell.endswith(('ff', 'latch')) and src_port in ('ar', 'ap'):
                kind = 'async'
            for src in conns[src_port]:
                if src.startswith("1'b"):
                    continue
                edges.setdefault(conns[dst_port][0], []).append((src, vals[0], kind))
    memo, busy = {}, set()

    def arrival(net):
        """{(launch, class): latest}"""
        if net in memo:
            return memo[net]
        if net in busy:
            return {}
        busy.add(net)
        result = {}
        if ports.get(net) == 'input' or (ports.get(net) == 'inout' and net not in obufs):
            result[(net, COMB)] = 0.0
        for src, delay, kind in edges.get(net, []):
            for (launch, cls), t in arrival(src).items():
                to = CLK if kind == 'clock' else (ASYNC if kind == 'async' and cls == COMB else cls)
                if t + delay > result.get((launch, to), -1e9):
                    result[(launch, to)] = t + delay
        busy.discard(net)
        memo[net] = result
        return result

    out = {}
    for pad, (name, conns) in obufs.items():
        paths = {src: vals for src, dst, vals in sdf[name]}
        data = arrival(conns['i'][0])
        oe = arrival(conns['oe'][0]) if not conns['oe'][0].startswith("1'b") else {}
        row = {}
        for cls, key in ((COMB, 'tPD'), (CLK, 'tCO'), (ASYNC, 'tAO')):
            ts = [t for (l, c), t in data.items() if c == cls]
            row[key] = max(ts) + paths['i'][0] if ts else None
        ts = list(oe.values())
        row['tOE'] = max(ts) + paths['oe'][3] if ts else None
        row['tOD'] = max(ts) + paths['oe'][4] if ts else None
        out[pad] = row
    return out


# ---------------------------------------------------------------------
# Simulation
# ---------------------------------------------------------------------

def vectors(data, clocks, n, seed):
    """phases: (assignments) - data inputs with the clocks low, then the
    clocks up, then down"""
    rng = random.Random(seed)
    phases = []
    for _ in range(n):
        phases.append({x: rng.randint(0, 1) for x in data} | {k: 0 for k in clocks})
        if clocks:
            phases.append({k: rng.randint(0, 1) for k in clocks})
            phases.append({k: 0 for k in clocks})
    return phases


def jedsim_levels(run, work, name, device, pins, phases, outputs):
    commands = []
    for phase in phases:
        commands.append('set ' + ' '.join(f'P{pins[n]}={v}' for n, v in phase.items()))
        commands.append('step')
    r = subprocess.run([str(run.bindir / ('jedsim' + run.suffix)), '--no-names', '-d', device, '-u',
                        str(run.library), f'{name}.jed'], cwd=work, input='\n'.join(commands) + '\nquit\n',
                       capture_output=True, text=True, timeout=300)
    rows = [dict(kv.split('=') for kv in line.split('| out:')[1].split())
            for line in r.stdout.splitlines() if '| out:' in line]
    check(r.returncode == 0 and len(rows) == len(phases), (name, r.stderr, r.stdout[-2000:]))
    return [{o: row.get(f'P{pins[o]}') for o in outputs} for row in rows]


def verilog_ident(name):
    keywords = {'reg', 'wire', 'begin', 'end', 'input', 'output', 'module', 'assign', 'or', 'and'}
    if re.fullmatch(r'[A-Za-z_][A-Za-z0-9_$]*', name) and name not in keywords:
        return name
    return '\\' + name + ' '


def iverilog_levels(work, module, vo, ports, phases, outputs, sdf=None):
    inputs = [p for p, d in ports.items() if d == 'input']
    lines = ['`timescale 1ns/1ps', 'module tb;']
    for p in inputs:
        lines.append(f'    reg {verilog_ident(p)} = 1\'b0;')
    for p in ports:
        if ports[p] != 'input':
            lines.append(f'    wire {verilog_ident(p)};')
    conns = ', '.join(f'.{verilog_ident(p)}({verilog_ident(p)})' for p in ports)
    lines.append(f'    {verilog_ident(module)} dut ({conns});')
    lines.append('    initial begin')
    if sdf:
        lines.append(f'        $sdf_annotate("{sdf}", dut);')
    for phase in phases:
        for n, v in phase.items():
            if n in ports:
                lines.append(f'        {verilog_ident(n)} = 1\'b{v};')
        lines.append('        #10;')
        lines.append('        $display("OUT ' + ' '.join(f'{o}=%b' for o in outputs) + '", '
                     + ', '.join(verilog_ident(o) for o in outputs) + ');')
    lines.append('        $finish;')
    lines.append('    end')
    lines.append('endmodule')
    (work / 'tb.v').write_text('\n'.join(lines) + '\n')
    sim = work / 'sim.out'
    p = subprocess.run(['iverilog', '-g2012', '-o', str(sim), 'tb.v', vo, str(CELLS)], cwd=work,
                       capture_output=True, text=True, timeout=120)
    check(p.returncode == 0, p.stdout + p.stderr)
    p = subprocess.run(['vvp', '-n', str(sim)], cwd=work, capture_output=True, text=True, timeout=300)
    check(p.returncode == 0, p.stdout + p.stderr)
    levels = {'1': 'H', '0': 'L', 'z': 'Z', 'x': 'X'}
    return [{kv.split('=')[0]: levels[kv.split('=')[1]] for kv in line.split()[1:]}
            for line in p.stdout.splitlines() if line.startswith('OUT ')]


def main():
    global CELLS
    bindir = Path(sys.argv[1]).resolve()
    CELLS = bindir.parent / 'share/fusecraft/verilog/atf150x_cells.v'
    check(CELLS.is_file(), f'{CELLS} is not staged')
    have_iverilog = shutil.which('iverilog') is not None and shutil.which('vvp') is not None
    checks = 0
    with tempfile.TemporaryDirectory(prefix='fit150x-verilog-') as tmp:
        run = Run(bindir, Path(tmp))
        for name, device, mode, dev, data, clocks, body in DESIGNS:
            src = run.cupl(name, device, mode, body)

            # the option changes nothing else; the alias is the same option
            plain, rc, out = run.fitter(src, name, mode, dev, '-str', 'timing_report', 'ON')
            check(rc == 0, out)
            timed, rc, out = run.fitter(src, name, mode, dev, '-str', 'timing_report', 'ON',
                                        '-str', 'Verilog_sim', 'sdf')
            check(rc == 0, (name, out))
            alias, rc, out = run.fitter(src, name, mode, dev, '-str', 'timing_report', 'ON',
                                        '-str', 'timing_netlist', 'on')
            check(rc == 0, (name, out))
            check(sorted([p.name for p in plain.iterdir()] + [f'{name}.sdo', f'{name}.vo'])
                  == sorted(p.name for p in timed.iterdir()), (name, sorted(timed.iterdir())))
            for f in plain.iterdir():
                a, b = f.read_bytes(), (timed / f.name).read_bytes()
                if f.suffix == '.fit':
                    # the command line, the run time and the lines that echo
                    # the option
                    keep = lambda d: [l for l in d.splitlines() if not l.startswith(b'fit15')
                                      and b' completed in ' not in l
                                      and not any(o.encode() in l for o in OPTION_LINES)]
                    a, b = keep(a), keep(b)
                check(a == b, (name, f.name, '\n'.join(difflib.unified_diff(
                    [str(x) for x in (a.splitlines() if isinstance(a, bytes) else a)],
                    [str(x) for x in (b.splitlines() if isinstance(b, bytes) else b)], lineterm='', n=0))))
            for ext in ('.vo', '.sdo'):
                check((timed / (name + ext)).read_bytes() == (alias / (name + ext)).read_bytes(), (name, ext))
            checks += 3

            # the SDF delays add up to the report
            vo = (timed / f'{name}.vo').read_text()
            sdo = (timed / f'{name}.sdo').read_text()
            check(re.search(r'\(SDFVERSION "3.0"\)\s*\(DESIGN "' + re.escape(name) + r'"\)\s*\(DATE "[^"]+"\)\s*'
                            r'\(VENDOR "FuseCraft"\)\s*\(PROGRAM "fit\d+"\)\s*\(VERSION "[^"]+"\)\s*'
                            r'\(DIVIDER \.\)\s*\(PROCESS "[^"]+"\)\s*\(TIMESCALE 1ns\)', sdo), sdo[:400])
            report = report_outputs(timed / f'{name}.fit')
            sums = path_delays(vo, sdo)
            check(report, (name, 'no outputs in the report'))
            for out_name, row in report.items():
                got = sums.get(out_name)
                check(got is not None, (name, out_name, sorted(sums)))
                for key in ('tPD', 'tCO', 'tAO', 'tOE', 'tOD'):
                    want = value(row[key])
                    have = got[key]
                    check((want is None) == (have is None)
                          and (want is None or abs(want - have) < 0.0501),
                          (name, out_name, key, row[key], have))
                checks += 1

            if not have_iverilog:
                continue
            # the netlist simulates like the fuse map
            ports, _ = parse_netlist(vo)
            pins = {}
            for m in re.finditer(r'^(\w+)\s*:\s*(\d+)\s*$', (timed / f'{name}.pin').read_text(), re.M):
                if int(m.group(2)) < 600:
                    pins[m.group(1)] = m.group(2)
            outputs = sorted(p for p, d in ports.items() if d != 'input')
            phases = vectors(data, clocks, 200, name)
            want = jedsim_levels(run, timed, name, device, pins, phases, outputs)
            got = iverilog_levels(timed, name, f'{name}.vo', ports, phases, outputs)
            check(len(got) == len(want), (name, len(got), len(want)))
            for i, (w, g) in enumerate(zip(want, got)):
                check(w == g, (name, i, phases[max(0, i - 3):i + 1], w, g))
            if name == 'oe':
                check(any(v == 'Z' for row in got for v in row.values()), (name, 'no Z seen'))
            checks += 1

        checks += option_checks(run)
        if have_iverilog:
            checks += timed_simulation(run)
        else:
            print('SKIP: iverilog not found; the netlists were not simulated')
    print(f'PASS: {checks} netlist checks')


def option_checks(run):
    """the values of the option, the formats that stay unsupported, a
    device without timing data"""
    body = DESIGNS[0][6]
    src = run.cupl('opt', 'f1502plcc44', 'legacy', body)
    files = lambda work: sorted(p.suffix for p in work.iterdir() if p.suffix in ('.vo', '.sdo'))
    for args, want in ((('Verilog_sim', 'Verilog'), ['.vo']), (('Verilog_sim', 'OFF'), []),
                       (('timing_netlist', 'off'), []), (('Verilog_sim', 'OFF', '-str', 'timing_netlist', 'on'), [])):
        work, rc, out = run.fitter(src, 'opt', 'legacy', 'P1502C44', '-str', *args)
        check(rc == 0 and files(work) == want, (args, rc, files(work), out))
    work, rc, out = run.fitter(src, 'opt', 'legacy', 'P1502C44', '-str', 'Verilog_sim', 'Verilog')
    check('Without an SDF file' in (work / 'opt.vo').read_text(), 'functional netlist header')
    for args in (('Vhdl_sim', 'sdf'), ('Out_Edif', 'on')):
        work, rc, out = run.fitter(src, 'opt', 'legacy', 'P1502C44', '-str', *args)
        check(rc == 3 and 'fit150x: Vhdl_sim / Out_Edif is not supported' in out, (args, rc, out))
    # the legacy property
    src = run.cupl('prop', 'f1502plcc44', 'legacy', body, 'property atmel {timing_netlist = on};\n')
    check(files(src) == ['.sdo', '.vo'], ('property', files(src)))
    # no timing table: the netlist without an SDF file
    src = run.cupl('nobe', 'f1508isptqfp100', 'extended', """\
property atmel {tech = ATF1508BE};
property atmel {timing_netlist = on};
pin 12 = a; pin 13 = b; pin 14 = y;
y = a & b;
""")
    check(files(src) == ['.vo'], ('1508BE', files(src)))
    check('Timing data for ATF1508BE is not available yet: no SDF file is written' in run.output, run.output)
    return 8


TIMED = """\
pin 43 = clk;
pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = en;
pin 16 = y; pin 17 = q; pin 18 = z;
y = a & b;
q.d = a # c; q.ck = clk;
z = a $ c; z.oe = en;
"""


def timed_simulation(run):
    """the SDF file annotated: measured delays against the report"""
    src = run.cupl('timed', 'f1502plcc44', 'legacy', 'property atmel {output_fast = on};\n' + TIMED)
    work, rc, out = run.fitter(src, 'timed', 'legacy', 'P1502C44', '-str', 'timing_report', 'ON',
                               '-str', 'Verilog_sim', 'sdf')
    check(rc == 0, out)
    report = report_outputs(work / 'timed.fit')
    tb = """\
`timescale 1ns/1ps
module tb;
    reg a = 0, b = 1, c = 0, en = 1, clk = 0;
    wire y, q, z;
    realtime t0;
    timed dut (.a(a), .b(b), .c(c), .en(en), .clk(clk), .y(y), .q(q), .z(z));
    initial begin
        $sdf_annotate("timed.sdo", dut);
        #50 clk = 1;
        #50 clk = 0;
        #50 a = 1; t0 = $realtime;
        @(y) $display("tPD %0.3f", $realtime - t0);
        #50 clk = 1; t0 = $realtime;
        @(q) $display("tCO %0.3f", $realtime - t0);
        #50 en = 0; t0 = $realtime;
        @(z) $display("tOD %0.3f %b", $realtime - t0, z);
        #50 en = 1; t0 = $realtime;
        @(z) $display("tOE %0.3f %b", $realtime - t0, z);
        #50 $finish;
    end
endmodule
"""
    (work / 'tb.v').write_text(tb)
    p = subprocess.run(['iverilog', '-g2012', '-gspecify', '-o', 'sim.out', 'tb.v', 'timed.vo', str(CELLS)], cwd=work,
                       capture_output=True, text=True, timeout=120)
    check(p.returncode == 0, p.stdout + p.stderr)
    p = subprocess.run(['vvp', '-n', 'sim.out'], cwd=work, capture_output=True, text=True, timeout=120)
    check(p.returncode == 0, p.stdout + p.stderr)
    got = dict(line.split()[:2] for line in p.stdout.splitlines() if line.startswith('t') and ' ' in line[:4])
    check(abs(float(got['tPD']) - value(report['y']['tPD'])) < 0.0501, (got, report['y']))
    check(abs(float(got['tCO']) - value(report['q']['tCO'])) < 0.0501, (got, report['q']))
    check(abs(float(got['tOD']) - value(report['z']['tOD'])) < 0.0501, (got, report['z']))
    check(abs(float(got['tOE']) - value(report['z']['tOE'])) < 0.0501, (got, report['z']))
    check(' z' in [l[-2:] for l in p.stdout.splitlines() if l.startswith('tOD')], p.stdout)

    # the netlist annotates itself with FUSECRAFT_SDF_ANNOTATE defined
    (work / 'tb2.v').write_text(tb.replace('        $sdf_annotate("timed.sdo", dut);\n', ''))
    p = subprocess.run(['iverilog', '-g2012', '-gspecify', '-DFUSECRAFT_SDF_ANNOTATE', '-o', 'sim2.out', 'tb2.v',
                        'timed.vo', str(CELLS)], cwd=work, capture_output=True, text=True, timeout=120)
    check(p.returncode == 0, p.stdout + p.stderr)
    p = subprocess.run(['vvp', '-n', 'sim2.out'], cwd=work, capture_output=True, text=True, timeout=120)
    got2 = dict(line.split()[:2] for line in p.stdout.splitlines() if line.startswith('t') and ' ' in line[:4])
    check(got2 == got, (got2, got))
    return 5


if __name__ == '__main__':
    main()
