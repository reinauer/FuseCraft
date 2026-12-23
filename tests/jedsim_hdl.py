# SPDX-License-Identifier: BSD-2-Clause
"""Simulate exported models against the independent design vectors."""
from jedsim_equations import Runner
from jedsim_packages import images
from jedsim_xepld import images as xe_images
from jedsim_isplsi import images as lsi_images
from jedsim_flash370 import images as flash_images
from jedsim_max5lab import images as lab_images
from jedsim_max7000 import images as max7_images
from jedsim_max9000 import images as max9_images
from jedsim_max5000 import images as max5_images
from jedsim_cr2 import images as cr2_images, special_images
from jedsim_project import fitted
import gzip
import json
import re
import os
import shutil
from pathlib import Path
import subprocess
import sys
import tempfile
import ghdl_simulator

ROOT = Path(__file__).resolve().parent


def run(args):
    p = subprocess.run(args, capture_output=True, text=True, timeout=90)
    if p.returncode:
        raise RuntimeError(f"{args}: {p.stdout[-400:]} {p.stderr[-500:]}")
    return p.stdout


def replay(tool, jed, meta, language, profile=None):
    def port(name):
        return 'P' + str(meta['pins'][name])

    args = [tool, '--equations', '--no-names', jed]
    graph = json.loads(run([*args, '--format=graph-json']))
    ports = [p['name'] for p in graph['ports']]
    nodes = {n[0] for n in graph['nodes']}
    for p in graph['ports']:
        assert p['data'] in nodes and p['enable'] in nodes, p
    for reg in graph['storage']:
        for key in ('q', 'data', 'enable', 'clock', 'clear', 'preset', 'sync_set'):
            assert reg[key] in nodes, (reg, key)
    inputs = meta['inputs'] + meta['bidir']
    outputs = [port(n) for n in meta['outputs']]
    assert set(outputs) <= set(ports), set(outputs) - set(ports)
    steps = [s.replace('-', 'z') for s in meta['steps']]
    Path('inputs').write_text('\n'.join(steps) + '\n')
    model = run([*args, '--format=' + language] + ([f'--profile={profile}'] if profile else []))
    ni = len(inputs)
    if profile == 'native' and language == 'verilog':
        # posedge also fires on the time-zero X to 1 change of an
        # inverted clock, which hardware never sees. VHDL rising_edge()
        # does not, so only the VHDL model replays the vectors here.
        Path('native.v').write_text(model)
        run(['iverilog', '-g2001', '-o', 'native.vvp', 'native.v'])
        return 0
    if language == 'verilog':
        wires = ', '.join(ports)
        connect = ', '.join(f'.{p}({p})' for p in ports)
        drive = '\n'.join(f'assign {port(n)} = stim[{i}];'
                          for i, n in enumerate(inputs) if port(n) in ports)
        Path('bench.v').write_text(model + f"""
module bench;
wire {wires};
reg [0:{ni-1}] stim, vectors [0:{len(steps)-1}];
integer i;
{drive}
recovered dut({connect});
initial begin
    $readmemb("inputs", vectors);
    for (i=0; i<{len(steps)}; i=i+1) begin
        stim = vectors[i];
        #10;
        $display("%b", {{{', '.join(outputs)}}});
    end
end
endmodule
""")
        run(['iverilog', '-g2001', '-o', 'bench.vvp', 'bench.v'])
        lines = run(['vvp', 'bench.vvp']).splitlines()
    else:
        connect = ', '.join(f'{p} => {p}' for p in ports)
        drive = '\n'.join(f"{port(n)} <= stim({i});" for i, n in enumerate(inputs, 1) if port(n) in ports)
        report = '\n'.join(f"write(outrow, std_logic'image({p})(2));" for p in outputs)
        Path('bench.vhd').write_text(model + f"""
library ieee;
use ieee.std_logic_1164.all;
use std.textio.all;
entity bench is end;
architecture test of bench is
    signal {', '.join(ports)} : std_logic;
begin
    dut: entity work.recovered port map({connect});
    process
        file vectors : text open read_mode is "inputs";
        variable row, outrow : line;
        variable c : character;
        variable stim : std_logic_vector(1 to {ni});
    begin
        while not endfile(vectors) loop
            readline(vectors, row);
            for i in stim'range loop
                read(row, c);
                case c is
                    when '0' => stim(i) := '0';
                    when '1' => stim(i) := '1';
                    when others => stim(i) := 'Z';
                end case;
            end loop;
            {drive}
            wait for 10 ns;
            {report}
            writeline(output, outrow);
        end loop;
        wait;
    end process;
end;
""")
        # FUSECRAFT_GHDL, the simulator bundled beside the tool, or PATH.
        ghdl = ghdl_simulator.find(Path(tool).parent) or 'ghdl'
        run([ghdl, '-a', '--std=93', 'bench.vhd'])
        lines = run([ghdl, '--elab-run', '--std=93', 'bench']).splitlines()
    assert len(lines) == len(steps), lines[:3]
    for i, (step, expected, actual) in enumerate(zip(steps, meta['expect'], lines)):
        drives = dict(zip(inputs, step))
        for name, exp, got in zip(meta['outputs'], expected, actual.upper()):
            if drives.get(name, 'z') == 'z':
                assert got == {'L': '0', 'H': '1', 'Z': 'Z', 'X': 'X'}[exp], (
                    jed, i, step, name, expected, actual)
    return len(steps)


def atf(tool, language):
    runner = Runner(tool.parent, tool.parent.parent / 'share/fusecraft/fusecraft.dl', Path.cwd())
    for family, package, jed in fitted(runner):
        # Use the fitter report as the pin oracle for unplaced inputs.
        report = jed.with_suffix('.fit').read_text()
        pins = {k: int(v) for k, v in re.findall(r'^(\w+) is placed at pin (\d+)', report, re.M)}
        steps = [f'{i:03b}' for i in range(8)]
        expected = ['LH'[v.count('1') % 2] + 'LH'[v.count('1') >= 2] for v in steps]
        replay(tool, jed, dict(pins=pins, inputs=list('abc'), outputs=list('yz'),
                               bidir=[], steps=steps, expect=expected), language)
        flags = [tool, '--equations', '--no-names', '--format=graph-json', jed]
        suffix = 'pqfp100' if package == 'qfp100' else package
        assert run(flags) == run([*flags, '-d', 'ATF' + family + 'AS', '--package', suffix])
    jed = runner.compile('f1504plcc44', """
pin 43=clk; pin 4=a; pin 8=q0; pin 9=q1; pin 11=q2;
q0.d = !q0; q1.d = q1 $ q0; q2.d = q2 $ (q1 & q0);
[q0..q2].ck = clk; [q0..q2].ar = a;
""", 'counter')
    assert jed
    steps = ['01'] + ['00', '10'] * 10 + ['11']
    expected = ['LLL'] + [f'{((i+1)//2)%8:03b}'.translate(str.maketrans('01', 'LH'))
                           for i in range(20)] + ['LLL']
    replay(tool, jed, dict(pins=dict(zip('ca012', (43, 4, 8, 9, 11))),
           inputs=list('ca'), outputs=list('210'), bidir=[], steps=steps,
           expect=expected), language)


def main():
    tool = Path(sys.argv[1]).resolve()
    if sys.argv[2] == 'vhdl':
        print('GHDL:', ghdl_simulator.find(tool.parent) or 'ghdl', flush=True)
    with tempfile.TemporaryDirectory() as tmp:
        prev = os.getcwd()
        try:
            os.chdir(tmp)
            shutil.copy(ROOT / 'jedsim' / 'eq22.pld', '.')
            run([tool.with_name('cupl' + tool.suffix), '-jxm1', '-u',
                 tool.parent.parent / 'share/fusecraft/fusecraft.dl', 'eq22.pld'])
            # Reset, OE, both register polarities and shared synchronous preset.
            data = dict(pins=dict(zip("cabdrzyuv", (1, 2, 3, 4, 5, 20, 21, 22, 23))),
                        inputs=list("cabdr"), outputs=list("zyuv"), bidir=[],
                        steps=['00000', '01001', '11001', '01001', '11001',
                               '01111', '11111', '11110'],
                        expect=['LZHL', 'LHHL', 'LHHH', 'LHHH', 'LHLL',
                                'HHLL', 'HHLH', 'HZHL'])
            atf(tool, sys.argv[2])
            for name, meta in lab_images():
                replay(tool, 'lab.pof', meta, sys.argv[2])
            for name, meta in max7_images():
                replay(tool, 'm7.pof', meta, sys.argv[2])
            for name, meta in max9_images():
                replay(tool, 'm9.pof', meta, sys.argv[2])
            for name, meta in max5_images():
                replay(tool, 'max.pof', meta, sys.argv[2])
            for name, meta in special_images():
                replay(tool, 'cr.jed', meta, sys.argv[2])
            for name, meta in cr2_images():
                replay(tool, 'cr.jed', meta, sys.argv[2])
            for name, meta in xe_images():
                replay(tool, 'xe.jed', meta, sys.argv[2])
            for name, meta in lsi_images():
                replay(tool, 'lsi.jed', meta, sys.argv[2])
            for name, meta in flash_images():
                replay(tool, 'flash.jed', meta, sys.argv[2])
            for path, count, meta in images():
                replay(tool, path, meta, sys.argv[2])
                replay(tool, path, meta, sys.argv[2], 'native')
            replay(tool, 'eq22.jed', data, sys.argv[2])
        finally:
            os.chdir(prev)
    total = 0
    for path in sorted(ROOT.glob('xc95*/*.json')):
        with tempfile.TemporaryDirectory() as tmp:
            prev = os.getcwd()
            try:
                os.chdir(tmp)
                jed = path.stem + '.jed'
                Path(jed).write_bytes(gzip.decompress(path.with_suffix('.jed.gz').read_bytes()))
                meta = json.loads(path.read_text())
                total += replay(tool, jed, meta, sys.argv[2])
                # The synthesizable ISE model must give the same pin levels.
                total += replay(tool, jed, meta, sys.argv[2], 'native')
                print(path.stem, total, flush=True)
            finally:
                os.chdir(prev)


if __name__ == '__main__':
    main()
