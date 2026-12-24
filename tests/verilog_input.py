#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compare synthesized ABS and fuse maps with simulation of the original RTL."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from urllib.parse import unquote


def run(args, cwd, expected=0):
    result = subprocess.run([str(arg) for arg in args], cwd=cwd,
                            capture_output=True, text=True, timeout=90)
    output = result.stdout + result.stderr
    assert result.returncode == expected, (args, result.returncode, output[-8000:])
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bin', required=True, type=Path)
    parser.add_argument('--library', required=True, type=Path)
    parser.add_argument('--yosys', default=os.environ.get('FUSECRAFT_YOSYS') or shutil.which('yosys'))
    parser.add_argument('--icarus-prefix', type=Path)
    args = parser.parse_args()
    suffix = '.exe' if os.name == 'nt' else ''
    tools = {}
    for name in ('iverilog', 'vvp'):
        bundled = args.icarus_prefix / 'bin' / (name + suffix) if args.icarus_prefix else None
        tools[name] = str(bundled) if bundled and bundled.is_file() else shutil.which(name)
    if not args.yosys or not all(tools.values()):
        print('Verilog regression needs Yosys and Icarus Verilog')
        return 77
    cupl = args.bin.resolve() / ('cupl' + suffix)
    csim = args.bin.resolve() / ('csim' + suffix)
    library = args.library.resolve()
    with tempfile.TemporaryDirectory(prefix='fusecraft rtl ') as directory:
        root = Path(directory)

        def compile_design(stem, device, source, pins, extra=(), error=None):
            path = root / (stem + '.v')
            path.write_text(source)
            sentinel = path.with_suffix('.pld')
            sentinel.write_text('Unrelated CUPL source; preserve it.\n')
            path.with_suffix('.pins').write_text(''.join(f'{name} : {pin}\n' for name, pin in pins.items()))
            command = [cupl, '-ja', '-u', '--yosys', args.yosys, '--top', 'rtl_top',
                       *extra, library, device, path]
            result = subprocess.run([str(a) for a in command], cwd=root,
                                    capture_output=True, text=True, timeout=90)
            output = result.stdout + result.stderr
            assert sentinel.read_text() == 'Unrelated CUPL source; preserve it.\n'
            (root / (stem + '.log')).write_text(output)
            if error:
                assert result.returncode != 0 and error in output, (error, output[-8000:])
                assert not path.with_suffix('.jed').exists()
                return path
            assert result.returncode == 0, output[-8000:]
            assert '[0022ca]' not in output, output[-8000:]
            if device in ('g22v10', 'g22v10lcc'):
                assert '[0016cb]' not in output, output[-8000:]
            assert path.with_suffix('.jed').is_file()
            mapping = json.loads(path.with_suffix('.rtlmap').read_text())
            assert {s['name']: s['pin'] for s in mapping['signals'] if not s['internal']} == pins
            assert path.with_suffix('.synth').is_file()
            return path

        def simulate(path, device, order, vectors):
            # ABS contains declared top-level pins. Physical fixed controls
            # such as V8's tied-low OE exist only in the JEDEC package model.
            mapping = json.loads(path.with_suffix('.rtlmap').read_text())
            top_pins = {signal['pin'] for signal in mapping['signals']
                        if not signal['internal']}
            assert top_pins <= set(order), (device, top_pins, order)
            columns = [index for index, pin in enumerate(order) if pin in top_pins]
            assert all(len(vector) == len(order) for vector in vectors)
            path.with_suffix('.si').write_text(
                'ORDER: ' + ','.join(f'P{order[index]}' for index in columns) +
                ';\nVECTORS:\n' + '\n'.join(
                    ''.join(vector[index] for index in columns) for vector in vectors) + '\n')
            run([csim, '-l', '-u', library, path.with_suffix('')], root)
            # Leave only the fuse map and SI: no source/ABS fallback is possible.
            for suffix in ('.abs', '.v', '.pld', '.synth'):
                path.with_suffix(suffix).unlink(missing_ok=True)
            path.with_suffix('.si').write_text(
                'ORDER: ' + ','.join(f'P{pin}' for pin in order) + ';\nVECTORS:\n' +
                '\n'.join(vectors) + '\n')
            run([csim, '-fl', '-u', library, device, path.with_suffix('')], root)

        counter = '''module rtl_top(input clk, input reset, output reg [3:0] count);
always @(posedge clk) if (reset) count <= 0; else count <= count + 1;
endmodule
'''
        testbench = '''module tb;
reg clk=0, reset=1;
wire [3:0] count;
rtl_top dut(clk, reset, count);
integer i;
initial begin
  for (i=0; i<24; i=i+1) begin
    clk=0; reset=(i==0 || i==19); #5; clk=1; #5;
    $display("TRACE %b %b", reset, count);
  end
  $finish;
end
endmodule
'''
        (root / 'reference.v').write_text(counter + testbench)
        run([tools['iverilog'], '-g2012', '-s', 'tb', '-o', 'reference.vvp', 'reference.v'], root)
        traces = [line.split()[1:] for line in run([tools['vvp'], 'reference.vvp'], root).splitlines()
                  if line.startswith('TRACE ')]
        assert len(traces) == 24
        for device, clock, reset_pin, output_pins, oe in (
                ('g22v10', 1, 2, [23, 22, 21, 20], None),
                ('g16v8', 1, 2, [19, 18, 17, 16], 11),
                ('g20v8', 1, 2, [22, 21, 20, 19], 13),
                ('g22v10lcc', 2, 3, [17, 18, 19, 20], None),
                ('g20v8lcc', 2, 3, [18, 19, 20, 21], 16)):
            pins = {'clk': clock, 'reset': reset_pin, **{f'count[{i}]': p for i, p in enumerate(output_pins)}}
            path = compile_design(device, device, counter, pins)
            order = [clock, reset_pin] + ([oe] if oe else []) + list(reversed(output_pins))
            vectors = ['C' + reset + ('0' if oe else '') + value.translate(str.maketrans('01', 'LH'))
                       for reset, value in traces]
            simulate(path, device, order, vectors)

        include = root / 'include files'
        include.mkdir()
        (include / 'sizes.vh').write_text('`define WIDTH 4\n')
        leaf = root / "leaf's $logic.v"
        leaf.write_text('`EMPTY module increment(input [3:0] q, output [3:0] d);\n'
                        'assign d = q + `STEP;\nendmodule\n')
        multiple = '''`include "sizes.vh"
module rtl_top(input clk, input reset, output reg [`WIDTH-1:0] count);
wire [`WIDTH-1:0] next_count;
increment next_value(count, next_count);
always @(posedge clk) if (reset) count <= 0; else count <= next_count;
endmodule
'''
        pins = {'clk': 1, 'reset': 2, **{f'count[{i}]': 23-i for i in range(4)}}
        path = compile_design("counter's $multi", 'g22v10', multiple, pins,
                              ['--source', leaf, '--include', include, '--define', 'STEP=(1 + 0)',
                               '--define', 'EMPTY='])
        simulate(path, 'g22v10', [1, 2, 20, 21, 22, 23],
                 ['C' + reset + value.translate(str.maketrans('01', 'LH')) for reset, value in traces])

        # Syntax diagnostics must name the original include, not the deleted
        # preprocessor temporary file, and retain that file's line number.
        (include / 'broken logic.vh').write_text('// Original source location\nassign y = ;\n')
        compile_design('include_error', 'g22v10',
                       'module rtl_top(input a, output y);\n'
                       '`include "broken logic.vh"\nendmodule\n',
                       {'a': 2, 'y': 23}, ['--include', include], error='syntax error')
        diagnostic = unquote((root / 'include_error.log').read_text())
        assert 'broken logic.vh:2:' in diagnostic, diagnostic[-8000:]

        internal = counter.replace('output reg [3:0] count', 'output y').replace(
            'always', "reg [3:0] count;\nassign y = count == 3;\nalways")
        for device, output_pin, oe in (('g22v10', 23, None), ('g16v8', 19, 11), ('g20v8', 22, 13)):
            path = compile_design(device + '_internal', device, internal,
                                  {'clk': 1, 'reset': 2, 'y': output_pin})
            simulate(path, device, [1, 2] + ([oe] if oe else []) + [output_pin],
                     ['C' + reset + ('0' if oe else '') + ('H' if int(value, 2) == 3 else 'L')
                      for reset, value in traces])
        for device, clock, reset_pin, output_pin in (
                ('f1502ispplcc44', 43, 1, 16), ('f1504ispplcc44', 43, 1, 16),
                ('f1508ispplcc84', 83, 1, 16), ('xc9536xlpc44', 5, 2, 19),
                ('lc4032v-tq44', 39, 2, 14)):
            path = compile_design(device, device, internal,
                                  {'clk': clock, 'reset': reset_pin, 'y': output_pin})
            simulate(path, device, [clock, reset_pin, output_pin],
                     ['C' + reset + ('H' if int(value, 2) == 3 else 'L') for reset, value in traces])

        logic = '''module rtl_top(input [3:0] a, output y, output z);
assign y = (a[0] & ~a[1]) | (a[2] & a[3]);
assign z = a[0] ^ a[1] ^ a[2] ^ a[3];
endmodule
'''
        for device, output_pins in (('g22v10', [23,22]), ('g16v8', [19,18]), ('g20v8', [22,21])):
            pins = {**{f'a[{i}]': i+2 for i in range(4)}, 'y': output_pins[0], 'z': output_pins[1]}
            path = compile_design(device + '_logic', device, logic, pins)
            vectors = []
            for value in range(16):
                bits = [(value >> i) & 1 for i in range(4)]
                y = (bits[0] and not bits[1]) or (bits[2] and bits[3])
                z = sum(bits) % 2
                vectors.append(''.join(map(str, bits)) + ('H' if y else 'L') + ('H' if z else 'L'))
            simulate(path, device, list(pins.values()), vectors)

        pins = {'clk': 1, 'reset': 2, **{f'count[{i}]': 23-i for i in range(4)}}
        compile_design('falling', 'g22v10', counter.replace('posedge', 'negedge'), pins,
                       error='rising-edge clock')
        compile_design('wrongclock', 'g22v10', counter, {**pins, 'clk': 3},
                       error='rising-edge clock')
        compile_design('initialized', 'g22v10', counter.replace('always', 'initial count = 0;\nalways'),
                       pins, error='init')
        async_counter = counter.replace('posedge clk)', 'posedge clk or posedge reset)')
        compile_design('v8_async', 'g16v8', async_counter,
                       {**pins, **{f'count[{i}]': 19-i for i in range(4)}},
                       error='unsupported asynchronous reset')
        compile_design('unknown', 'g22v10', "module rtl_top(output y); assign y = 1'bx; endmodule\n",
                       {'y': 23}, error='Exporting x-bit')
        print('Verified RTL synthesis, small-chip placement, ABS and JEDEC simulation')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
