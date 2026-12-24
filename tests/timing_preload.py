#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compare fitted preload vectors with csim and check emitted limits.

Usage: timing_preload.py BIN_DIR IVERILOG VVP
"""
from decimal import Decimal
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

import fit150x_verilog as atf
import xc95fit_verilog as xc

ROOT = Path(__file__).resolve().parents[1]


def check_limits(vo, sdf):
    cells = {}
    for match in re.finditer(r'\(INSTANCE ([^)]*)\)(.*?)(?=\(CELL |\Z)', sdf, re.S):
        limits = {}
        for item in re.finditer(r'\((SETUP|HOLD) (\w+) \((?:pos|neg)edge \w+\) \(([^:]+):', match[2]):
            limits[(item[1], item[2])] = int(Decimal(item[3]) * 1000)
        cells[match[1].replace('\\$', '$')] = limits
    checked = 0
    for match in re.finditer(r'^\s*(?:atf150x|xc95xl)_(dff|tff|latch) #\((.*?)\) (\S+) ', vo, re.M):
        params = {key: int(value) for key, value in re.findall(r'\.(\w+)\((\d+)\)', match[2])}
        limits = cells[match[3]]
        port = 't' if match[1] == 'tff' else 'd'
        assert params['TIMING_CHECKS'] == 1, params
        for param, kind, signal in [('SETUP_PS', 'SETUP', port), ('HOLD_PS', 'HOLD', port),
                                    ('CE_SETUP_PS', 'SETUP', 'ce'), ('CE_HOLD_PS', 'HOLD', 'ce')]:
            assert params[param] == limits.get((kind, signal), 0), (match[3], param, params, limits)
        checked += 1
    assert checked, 'No fitted storage checked'


def simulate(work, name, family, inverted, bindir):
    vo = (work / f'{name}.vo').read_text()
    check_limits(vo, (work / f'{name}.sdo').read_text())
    ports = {m[2]: (m[1], int(m[3])) for m in re.finditer(
        r'^\s*(input|output|inout) (\w+);\s*// pin P?(\d+)', vo, re.M)}
    preload = {m[2]: int(m[1]) for m in re.finditer(
        r'// FUSECRAFT_PRELOAD (\d+) (\S+)', vo)}
    registers = re.findall(r'// FUSECRAFT_REGISTER (\S+) (\S+)', vo)
    assert len(preload) == 1 and registers, (preload, registers)
    alias, pin = next(iter(preload.items()))
    # An inverted ATF output uses a buried register at the input pad.
    # The inversion is combinational; preloading the output is invalid.
    buried = family == 'atf' and inverted
    assert alias == ('d' if buried else 'q'), (family, inverted, preload)
    assert ports[alias][1] == pin
    def observed(raw):
        return ('0' if raw == '1' else '1') if buried and raw in '01' else raw
    def normal(clock, data, result):
        return (clock + data + '0' + result.upper().replace('1', 'H').replace('0', 'L'), result)
    def load(raw, reset='0'):
        values = ['P', '0', reset, 'N']
        values[['clk', 'd', 'rst', 'q'].index(alias)] = raw
        return (''.join(values), None)
    rows = [load('1'), normal('0', '0', observed('1')),
            normal('C', '0', '0' if inverted else '1'),
            load('0'), normal('0', '1', observed('0')),
            normal('C', '1', '1' if inverted else '0'),
            load('X'), normal('0', '0', 'x'),
            load('Z' if buried else 'N'), normal('0', '0', 'x'),
            load('1'), normal('1', '1', ('1' if inverted else '0') if family == 'xc' else observed('1')),
            normal('0', '1', ('1' if inverted else '0') if family == 'xc' else observed('1')),
            normal('C', '1', '1' if inverted else '0')]
    device = 'f1502plcc44' if family == 'atf' else 'xc9536xlvq44'
    (work / f'{name}.pld').write_text(f'Name {name}; Device {device};\n' + ''.join(
        f'pin {p}=P{p};\n' for _, p in ports.values()))
    order = ','.join(('!' if key == 'd' else '') + f'P{ports[key][1]}'
                     for key in ('clk', 'd', 'rst', 'q'))
    (work / f'{name}.si').write_text(f'ORDER:{order};\nVECTORS:\n' +
                                  '\n'.join(row for row, _ in rows) + '\n')
    suffix = '.exe' if os.name == 'nt' else ''
    result = subprocess.run([str(bindir / ('csim' + suffix)), '-fl', name], cwd=work,
                            text=True, capture_output=True)
    assert result.returncode == 0, (family, inverted, result.stdout, result.stderr,
                                    (work / f'{name}.so').read_text())
    lines = ['`timescale 1ps/1ps', 'module tb;', 'reg clk,d,rst;', 'wire q;',
             f'{name} dut (.clk(clk), .d(d), .rst(rst), .q(q));', 'initial begin',
             '$dumpfile("preload.vcd"); $dumpvars(0,dut);', 'clk=0;d=0;rst=0; #100000;']
    active = False
    for row, expected in rows:
        is_preload = 'P' in row
        if is_preload and not active:
            lines.append('dut.fusecraft$preload_begin;')
        if active and not is_preload:
            lines.append('dut.fusecraft$preload_end;')
        active = is_preload
        if is_preload:
            for key, token in zip(('clk', 'd', 'rst', 'q'), row):
                if key == alias:
                    if token in '01X':
                        lines.append(f"dut.fusecraft$preload({pin},1'b{token.lower()});")
                    if ports[key][0] == 'input':
                        lines.append(f"{key}=1'bz;")
                elif ports[key][0] == 'input':
                    value = token.lower() if token in '01X' else 'z'
                    lines.append(f"{key}=1'b{value};")
            lines.append('#100000;')
        else:
            lines.append(f'd={1-int(row[1])}; rst=0;')
            if row[0] == 'C':
                lines.append('clk=0; #25000; clk=1; #50000; clk=0; #25000;')
            else:
                lines.append(f'clk={row[0]}; #100000;')
            lines.append(f'if(q!==1\'b{expected}) $display("BAD_STATE {row} %b",q);')
    lines += ['$display("COMPLETE"); $finish;', 'end', 'endmodule']
    (work / 'tb.v').write_text('\n'.join(lines))
    cells = ROOT / ('src/fit150x/atf150x_cells.v' if family == 'atf' else 'src/xc95fit/xc95xl_cells.v')
    compile_args = [sys.argv[2], '-g2012', '-gspecify', '-DFUSECRAFT_SDF_ANNOTATE',
                    '-DFUSECRAFT_TIMING_CHECKS', '-I', str(ROOT / 'src/shared'),
                    '-s', 'tb', '-o', 'preload.vvp', 'tb.v', f'{name}.vo', str(cells)]
    result = subprocess.run(compile_args, cwd=work, text=True, capture_output=True)
    assert result.returncode == 0, result.stdout + result.stderr
    result = subprocess.run([sys.argv[3], 'preload.vvp'], cwd=work, text=True, capture_output=True)
    assert result.returncode == 0 and 'COMPLETE' in result.stdout, result.stdout + result.stderr
    assert 'BAD_STATE' not in result.stdout, result.stdout
    assert 'FUSECRAFT_TIMING_VIOLATION' not in result.stdout, result.stdout
    assert (work / 'preload.vcd').stat().st_size > 200

    # SDF is causal: a reset asserted throughout preload remains active
    # inside the chip briefly after its external pin is deasserted. That
    # resets the register on release. The untimed engine sees the new pin
    # level immediately and therefore retains the preload instead.
    raw = '0' if family == 'xc' and inverted else '1'
    first, _ = load(raw, '1')
    last, _ = normal('0', '0', observed(raw))
    (work / f'{name}.si').write_text(f'ORDER:{order};\nVECTORS:\n{first}\n{last}\n')
    result = subprocess.run([str(bindir / ('csim' + suffix)), '-fl', name], cwd=work,
                            text=True, capture_output=True)
    assert result.returncode == 0, result.stdout + result.stderr
    timed = ['`timescale 1ps/1ps', 'module tb;', 'reg clk,d,rst;', 'wire q;',
             f'{name} dut (.clk(clk), .d(d), .rst(rst), .q(q));', 'initial begin',
             'clk=0;d=0;rst=0; #100000; dut.fusecraft$preload_begin;',
             f"dut.fusecraft$preload({pin},1'b{raw}); clk=1'bz; rst=1;",
             "d=1'bz;" if buried else 'd=0;', '#100000;',
             'dut.fusecraft$preload_end; clk=0; d=1; rst=0; #100000;',
             f'if(q!==1\'b{int(inverted)}) $display("BAD_STATE timed reset %b",q);',
             '$display("COMPLETE"); $finish;', 'end', 'endmodule']
    (work / 'tb.v').write_text('\n'.join(timed))
    result = subprocess.run(compile_args, cwd=work, text=True, capture_output=True)
    assert result.returncode == 0, result.stdout + result.stderr
    result = subprocess.run([sys.argv[3], 'preload.vvp'], cwd=work, text=True, capture_output=True)
    assert result.returncode == 0 and 'COMPLETE' in result.stdout, result.stdout + result.stderr
    assert 'BAD_STATE' not in result.stdout, result.stdout


def main():
    bindir = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix='fusecraft-preload-') as temp:
        root = Path(temp)
        a, x = atf.Run(bindir, root), xc.Run(bindir, root)
        for inverted in (False, True):
            for family, run in [('atf', a), ('xc', x)]:
                name = f'preload_{family}_{int(inverted)}'
                output = '!q' if inverted else 'q'
                body = (f'pin 43=clk; pin 4=d; pin 1=rst; pin 16={output};' if family == 'atf'
                        else f'pin=clk; pin=d; pin=rst; pin={output};')
                body += 'q.d=d; q.ck=clk; q.ar=rst;\n'
                if family == 'atf':
                    work = run.cupl(name, 'f1502plcc44', 'legacy', body,
                                    'property atmel {timing_netlist=on};\n')
                else:
                    work = run.cupl(name, 'xc9536xlvq44', body +
                                    'property xilinx {timing_netlist=on};\n')
                simulate(work, name, family, inverted, bindir)
        # Generated task names must not reserve otherwise legal source
        # signals. Dollar signs are reserved to the emitted hardware.
        for family, run in [('atf', a), ('xc', x)]:
            name = f'namespace_{family}'
            outputs = ['fusecraft_preload', 'fusecraft_preload_begin', 'fusecraft_preload_end']
            body = 'pin 43=clk; pin 4=d;\n' if family == 'atf' else 'pin=clk;pin=d;\n'
            body += ''.join(f'pin {16+i if family == "atf" else ""}={signal};\n'
                            for i, signal in enumerate(outputs))
            body += ('fusecraft_preload.d=d; fusecraft_preload.ck=clk;\n'
                     'fusecraft_preload_begin=d; fusecraft_preload_end=!d;\n')
            if family == 'atf':
                work = run.cupl(name, 'f1502plcc44', 'legacy', body,
                                'property atmel {timing_netlist=on};\n')
            else:
                work = run.cupl(name, 'xc9536xlvq44', body +
                                'property xilinx {timing_netlist=on};\n')
            cells = ROOT / ('src/fit150x/atf150x_cells.v' if family == 'atf'
                            else 'src/xc95fit/xc95xl_cells.v')
            result = subprocess.run([sys.argv[2], '-g2012', '-s', name, '-o', 'namespace.vvp',
                                     f'{name}.vo', str(cells)], cwd=work,
                                    text=True, capture_output=True)
            assert result.returncode == 0, result.stdout + result.stderr
    print('PASS: ATF150x/XC9500XL fitted preload, inversion, buried pads and SDF limits')


if __name__ == '__main__':
    main()
