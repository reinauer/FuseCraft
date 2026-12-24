#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""-str Verilog_sim sdf (timing_netlist): the Verilog netlist (.vo) and
SDF file (.sdo) of xc95fit.

Each design is compiled through cupl for an XC9500XL or XC9500 device,
and xc95fit is run again on the PLA without the option, with it and with
its alias.
The designs cover combinational logic with active-low outputs and Verilog
keywords as names (the design itself is named reg), registers on global
and product-term clocks with global and product-term reset and preset, a
buried counter, product-term and global output enables, and sums that
take product terms from their neighbours; for the XC9500 also local
feedback, the interconnect, both clock edges and an inverted global
output enable. The checks:

  - the option changes no other output: the JEDEC file and the fit report
    are byte-identical;
  - the SDF delays along every path of the netlist add up to the delays
    of the path delay report (tPD, tCO, tAO and tOE of each output);
  - with Icarus Verilog: the netlist and the cell library simulate like
    the fitted JEDEC file.  jedsim steps the fuse map with random input
    vectors, the netlist gets the same vectors, and every output level
    (H, L, Z) must agree after every step.  Two designs are simulated with
    the SDF file annotated, from the testbench and with
    FUSECRAFT_SDF_ANNOTATE, and the delays of their outputs are measured
    against the report;
  - -str Verilog_sim Verilog writes the netlist alone, OFF neither file.

Without iverilog on PATH the simulations are skipped with a message.

    xc95fit_verilog.py BIN_DIR
"""
import os
from pathlib import Path
import random
import re
import shutil
import subprocess
import sys
import tempfile

CELLS = None

# name, device, data inputs, clock inputs, body (clock inputs change in
# steps of their own, so that no data input and no clock edge change at
# the same time)
DESIGNS = [
    ('reg', 'xc9536xlvq44', ['a', 'b', 'c', 'wire'], [], """\
pin = a; pin = b; pin = c; pin = wire;
pin = y; pin = !yn; pin = begin; pin = x;
y = a & b # !c & wire;
yn = a & c;
begin = a $ b $ c;
x = !(a # b);
"""),
    ('regs', 'xc9572xltq100', ['a', 'b', 'c', 'rst'], ['clk', 'pck'], """\
pin 22 = clk; pin 99 = rst;
pin = a; pin = b; pin = c; pin = pck;
pin = q; pin = w; pin = y; pin = p;
pinnode = [n0..2];
q.d = a # c; q.ck = clk; q.ar = rst;
w.d = b $ a; w.ck = pck & c;
p.d = a & b; p.ck = clk; p.ap = c & !b;
n0.t = 'b'1; n1.t = n0; n2.t = n0 & n1;
[n0..2].ck = clk; [n0..2].ar = rst;
y = n2 & n1 # n0 & a;
"""),
    ('oe', 'xc9536xlvq44', ['a', 'b', 'c', 'en', 'oe'], [], """\
pin 5 = oe;
pin = a; pin = b; pin = c; pin = en;
pin = z; pin = y; pin = v; pin = !w;
z = a $ c; z.oe = en & b;
y = a & b; y.oe = oe;
v = b # c; v.oe = c & en;
w = a & !c;
"""),
    ('wide', 'xc95144xltq100', ['a0', 'a1', 'a2', 'a3', 'a4', 'a5', 'a6', 'a7'], [], """\
pin = [a0..7]; pin = prime; pin = par;
field v = [a7..0];
prime = v:[2,3,5,7,11,13,17,19,23,29,31,37,41,43,47,53,59,61,67,71,73,79,83,89,97,
           101,103,107,109,113,127,131,137,139,149,151,157,163,167,173,179,181,191,193,197,199,
           211,223,227,229,233,239,241,251];
par = a0 $ a1 $ a2 $ a3 $ a4 $ a5;
"""),
    # XC9500: local feedback (f) and the interconnect (z), both clock
    # edges, product-term reset, an inverted global output enable
    ('regs5', 'xc9572pc84', ['a', 'b', 'c', 'rst', 'en'], ['clk'], """\
pin 9 = clk; pin 74 = rst; pin 76 = en;
pin 1 = a; pin 2 = b; pin 3 = c;
pin 4 = q; pin 5 = f; pin 19 = z; pin 21 = r; pin 25 = s; pin 26 = t; pin 31 = u; pin 33 = n;
q.d = a $ q; q.ck = clk;
z = q & b;
f = q & c;
r.d = b; r.ck = clk; r.ar = rst;
s.d = b # s; s.ck = clk; s.ar = a & c;
t = a # c; t.oe = !en;
u = b; u.oe = a & c;
n.d = a; n.ck = !clk;
"""),
    ('comb5', 'xc9536pc44', ['a', 'b', 'c', 'd'], [], """\
pin = a; pin = b; pin = c; pin = d; pin = y; pin = !w; pin = v;
y = a & b # !c & d;
w = a $ d;
v = b # c; v.oe = a;
"""),
    # XC9500: the AND of forty registers, more than a block has inputs,
    # two of every three complemented: some of them in a wired AND of the
    # interconnect, complemented ones driving it inverted; z reads two of
    # them alone
    ('wand5', 'xc9572pc84', ['d0', 'd1', 'd2', 'd3', 'ld'], ['clk'], """\
pin = clk; pin = ld; pin = [d0..d3]; pin = y; pin = z;
pinnode = [q0..q39];
[q0..q39].ck = clk;
z = q38 & q1 # !q37 & q0;
""" + ''.join('q%d.d = ld & %sd%d # !ld & q%d;\n' % (i, '' if i % 3 == 0 else '!', i % 4, i)
             for i in range(40)) +
     'y = ' + '\n  & '.join(('q%d' if i % 3 == 0 else '!q%d') % i for i in range(40)) + ';\n'),
    # XC9500: a buried node with an output enable, kept as such with
    # -optimize density: its macrocell drives the interconnect only while
    # the enable is on
    ('gated5', 'xc9572pc84', ['a0', 'a1', 'a2', 'a3', 'e0', 'e1', 'x0', 'x1'], [], """\
pin = [a0..a3]; pin = [e0, e1]; pin = [x0, x1]; pin = [y0, y1, y2];
pinnode = n;
n = a0 $ a1 $ a2 $ a3;
n.oe = e0 & e1;
y0 = n & x0;
y1 = n & x1;
y2 = n & !x0;
""", '-optimize', 'density'),
]


class Run:
    def __init__(self, bindir, root):
        self.bindir = bindir
        self.root = root
        self.suffix = '.exe' if os.name == 'nt' else ''
        self.count = 0

    def env(self):
        e = dict(os.environ, SOURCE_DATE_EPOCH='1700000000', TZ='UTC')
        return e

    def cupl(self, name, device, body):
        work = self.root / f'{self.count}-{name}'
        self.count += 1
        work.mkdir()
        text = f'Name {name}; Device {device};\nproperty xilinx {{timing_report = on}};\n' + body
        (work / f'{name}.pld').write_text(text)
        p = subprocess.run([str(self.bindir / ('cupl' + self.suffix)), '-jx', f'{name}.pld'], cwd=work,
                           env=self.env(), capture_output=True, text=True, timeout=300)
        out = p.stdout + p.stderr
        assert p.returncode == 0 and f'{name}.jed written' in out, (name, out)
        return work

    def fitter(self, src, name, *extra):
        """xc95fit on src/<name>.pla in a directory of its own"""
        work = self.root / f'{self.count}-{name}-fit'
        self.count += 1
        work.mkdir()
        shutil.copy2(src / f'{name}.pla', work / f'{name}.pla')
        p = subprocess.run([str(self.bindir / f'xc95fit{self.suffix}'), f'{name}.pla', *extra], cwd=work,
                           env=self.env(), capture_output=True, text=True, timeout=300)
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
    start = text.index('\n** Path Delays **\n')
    rows, part = {}, False
    for line in text[start:].splitlines():
        if line == 'Outputs':
            part = True
            continue
        if not line.strip():
            part = False
            continue
        if part and not line.startswith('Pin '):
            f = line.split()
            rows[f[1]] = dict(pin=f[0], tPD=f[4], tCO=f[6], tAO=f[8], tOE=f[10])
    return rows


def report_pins(fit):
    """{signal: pin} of the pin list of the fit report"""
    return {m.group(2): m.group(1) for m in
            re.finditer(r'^\s+(P\d+)\s+\S+\s+\S+\s+(\S+)$', fit.read_text(), re.M)}


def value(v):
    return None if v == '-' else float(v)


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
    for m in re.finditer(r'^\s*(xc95xl_\w+)\s*(?:#\(.*?\)\s*)?(' + IDENT + r')\s*\((.*)\);\s*$', text, re.M):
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
        if cell == 'xc95xl_obuf':
            obufs[conns['pad'][0]] = (name, conns)
            continue
        for src_port, dst_port, vals in sdf.get(name, []):
            kind = 'same'
            if cell in ('xc95xl_dff', 'xc95xl_tff') and src_port == 'clk':
                kind = 'clock'
            elif cell in ('xc95xl_dff', 'xc95xl_tff') and src_port in ('ar', 'ap'):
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
        if ports.get(net) in ('input', 'inout'):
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
        data = arrival(conns['i'][0]) if not conns['i'][0].startswith("1'b") else {}
        oe = arrival(conns['oe'][0]) if not conns['oe'][0].startswith("1'b") else {}
        row = {}
        for cls, key in ((COMB, 'tPD'), (CLK, 'tCO'), (ASYNC, 'tAO')):
            ts = [t for (l, c), t in data.items() if c == cls]
            row[key] = max(ts) + paths['i'][0] if ts else None
        # an output enable from a pad: tOE; from a register: tCO
        ts = [t for (l, c), t in oe.items() if c == COMB]
        row['tOE'] = max(ts) + paths['oe'][0] if ts else None
        ts = [t + paths['oe'][0] for (l, c), t in oe.items() if c == CLK]
        if ts:
            row['tCO'] = max(ts + [row['tCO'] or 0])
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


def jedsim_levels(run, work, name, pins, phases, outputs):
    commands = []
    for phase in phases:
        commands.append('set ' + ' '.join(f'{pins[n]}={v}' for n, v in phase.items()))
        commands.append('step')
    r = subprocess.run([str(run.bindir / ('jedsim' + run.suffix)), '-e', ';'.join(commands), f'{name}.jed'],
                       cwd=work, capture_output=True, text=True, timeout=300)
    rows = [dict(kv.split('=') for kv in line.split('| out:')[1].split())
            for line in r.stdout.splitlines() if '| out:' in line]
    check(r.returncode == 0 and len(rows) == len(phases), (name, r.stderr, r.stdout[-2000:]))
    return [{o: row.get(pins[o]) for o in outputs} for row in rows]


def verilog_ident(name):
    keywords = {'reg', 'wire', 'begin', 'end', 'input', 'output', 'module', 'assign', 'or', 'and'}
    if re.fullmatch(r'[A-Za-z_][A-Za-z0-9_$]*', name) and name not in keywords:
        return name
    return '\\' + name + ' '


def compile_run(work, sources, defines=(), timed=False):
    sim = work / 'sim.out'
    args = ['iverilog', '-g2012'] + (['-gspecify'] if timed else []) + [f'-D{d}' for d in defines]
    p = subprocess.run(args + ['-o', str(sim)] + [str(s) for s in sources] + [str(CELLS)], cwd=work,
                       capture_output=True, text=True, timeout=120)
    check(p.returncode == 0, p.stdout + p.stderr)
    p = subprocess.run(['vvp', '-n', str(sim)], cwd=work, capture_output=True, text=True, timeout=300)
    check(p.returncode == 0, p.stdout + p.stderr)
    return p.stdout


def testbench_head(module, ports):
    inputs = [p for p, d in ports.items() if d == 'input']
    lines = ['`timescale 1ns/1ps', 'module tb;']
    for p in inputs:
        lines.append(f'    reg {verilog_ident(p)} = 1\'b0;')
    for p in ports:
        if ports[p] != 'input':
            lines.append(f'    wire {verilog_ident(p)};')
    conns = ', '.join(f'.{verilog_ident(p)}({verilog_ident(p)})' for p in ports)
    lines.append(f'    {verilog_ident(module)} dut ({conns});')
    return lines


def iverilog_levels(work, module, vo, ports, phases, outputs):
    lines = testbench_head(module, ports)
    lines.append('    initial begin')
    for phase in phases:
        for n, v in phase.items():
            if n in ports:
                lines.append(f'        {verilog_ident(n)} = 1\'b{v};')
        lines.append('        #10;')
        lines.append('        $display("OUT ' + ' '.join(f'{o}=%b' for o in outputs) + '", '
                     + ', '.join(verilog_ident(o) for o in outputs) + ');')
    lines += ['        $finish;', '    end', 'endmodule']
    (work / 'tb.v').write_text('\n'.join(lines) + '\n')
    out = compile_run(work, ['tb.v', vo])
    levels = {'1': 'H', '0': 'L', 'z': 'Z', 'x': 'X'}
    return [{kv.split('=')[0]: levels[kv.split('=')[1]] for kv in line.split()[1:]}
            for line in out.splitlines() if line.startswith('OUT ')]


def measure(work, module, vo, ports, setup, change, outputs, annotate):
    """the time from the change of one input to the change of each
    output, with the SDF file annotated"""
    lines = testbench_head(module, ports)
    for o in outputs:
        lines.append(f'    always @({verilog_ident(o)}) if ($realtime > 500) '
                     f'$display("CHANGE {o} %0.3f", $realtime - 1000);')
    lines.append('    initial begin')
    if annotate:
        lines.append(f'        $sdf_annotate("{module}.sdo", dut);')
    for n, v in setup.items():
        lines.append(f'        {verilog_ident(n)} = 1\'b{v};')
    lines.append('        #1000;')
    for n, v in change.items():
        lines.append(f'        {verilog_ident(n)} = 1\'b{v};')
    lines += ['        #200;', '        $finish;', '    end', 'endmodule']
    (work / 'tbt.v').write_text('\n'.join(lines) + '\n')
    out = compile_run(work, ['tbt.v', vo], () if annotate else ('FUSECRAFT_SDF_ANNOTATE',), timed=True)
    got = {}
    for line in out.splitlines():
        if line.startswith('CHANGE '):
            _, o, t = line.split()
            got.setdefault(o, float(t))
    return got


def main():
    global CELLS
    bindir = Path(sys.argv[1]).resolve()
    CELLS = bindir.parent / 'share/fusecraft/verilog/xc95xl_cells.v'
    check(CELLS.is_file(), f'{CELLS} is not staged')
    have_iverilog = shutil.which('iverilog') is not None and shutil.which('vvp') is not None
    checks = 0
    with tempfile.TemporaryDirectory(prefix='xc95fit-verilog-') as tmp:
        run = Run(bindir, Path(tmp))
        for name, device, data, clocks, body, *opts in DESIGNS:
            src = run.cupl(name, device, body)

            # the option changes nothing else; the alias is the same option
            plain, rc, out = run.fitter(src, name, *opts)
            check(rc == 0, out)
            timed, rc, out = run.fitter(src, name, *opts, '-str', 'Verilog_sim', 'sdf')
            check(rc == 0, (name, out))
            alias, rc, out = run.fitter(src, name, *opts, '-str', 'timing_netlist', 'ON')
            check(rc == 0, (name, out))
            for ext in ('.jed', '.fit'):
                check((plain / (name + ext)).read_bytes() == (timed / (name + ext)).read_bytes(), (name, ext))
            for ext in ('.vo', '.sdo'):
                check((timed / (name + ext)).read_bytes() == (alias / (name + ext)).read_bytes(), (name, ext))
            check(not (plain / (name + '.vo')).exists(), name)
            checks += 1
            fit = (timed / f'{name}.fit').read_text()
            if name == 'wand5':
                check('Wired ANDs on the interconnect: 1,' in fit, fit)
            if name == 'gated5':
                check('Nodes whose output enable gates the interconnect: 1' in fit, fit)

            # the SDF delays add up to the report
            vo = (timed / f'{name}.vo').read_text()
            sdo = (timed / f'{name}.sdo').read_text()
            report = report_outputs(timed / f'{name}.fit')
            sums = path_delays(vo, sdo)
            for signal, row in report.items():
                check(signal in sums, (name, signal, sorted(sums)))
                for key in ('tPD', 'tCO', 'tAO', 'tOE'):
                    want, got = value(row[key]), sums[signal][key]
                    check((want is None) == (got is None) and (want is None or abs(want - got) < 0.051),
                          (name, signal, key, want, got))
                    checks += 1

            if not have_iverilog:
                continue
            ports, _ = parse_netlist(vo)
            pins = report_pins(timed / f'{name}.fit')
            outputs = [p for p, d in ports.items() if d != 'input']
            phases = vectors(data, clocks, 150, sum(map(ord, name)))
            want = jedsim_levels(run, timed, name, pins, phases, outputs)
            got = iverilog_levels(timed, name, f'{name}.vo', ports, phases, outputs)
            check(len(got) == len(want), (name, len(got), len(want)))
            for i, (w, g) in enumerate(zip(want, got)):
                check(w == g, (name, i, phases[max(0, i - 2):i + 1], w, g))
                checks += 1

            # timed: the delays of the outputs against the report
            if name == 'reg':
                setup, change = dict(a=0, b=1, c=1, wire=0), dict(a=1)
                expect = {'y': value(report['y']['tPD']), 'yn': value(report['yn']['tPD']),
                          'begin': value(report['begin']['tPD'])}
            elif name == 'regs':
                setup, change = dict(a=1, b=0, c=0, rst=0, clk=0, pck=0), dict(clk=1)
                expect = {'q': value(report['q']['tCO'])}
            elif name == 'regs5':
                setup, change = dict(a=1, b=1, c=1, rst=0, en=0, clk=0), dict(clk=1)
                expect = {o: value(report[o]['tCO']) for o in ('q', 'f', 'z')}
            else:
                continue
            for annotate in (True, False):
                got = measure(timed, name, f'{name}.vo', ports, setup, change, list(expect), annotate)
                for o, t in expect.items():
                    check(o in got and abs(got[o] - t) < 0.051, (name, annotate, o, got.get(o), t))
                    checks += 1

        # -str Verilog_sim Verilog: the netlist alone; OFF: neither file
        name = DESIGNS[0][0]
        work, rc, out = run.fitter(src.parent / f'0-{name}', name, '-str', 'Verilog_sim', 'Verilog')
        check(rc == 0 and (work / f'{name}.vo').is_file() and not (work / f'{name}.sdo').exists(), out)
        check('FUSECRAFT_SDF_ANNOTATE' not in (work / f'{name}.vo').read_text(), name)
        work, rc, out = run.fitter(src.parent / f'0-{name}', name, '-str', 'timing_netlist', 'ON',
                                   '-str', 'Verilog_sim', 'OFF')
        check(rc == 0 and not (work / f'{name}.vo').exists() and not (work / f'{name}.sdo').exists(), out)
        checks += 2
    if not have_iverilog:
        print('iverilog is not installed: the simulations are skipped')
    print(f'xc95fit Verilog netlists: {checks} checks')


if __name__ == '__main__':
    main()
