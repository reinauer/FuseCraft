#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check ABS physical-pin names without changing source-name semantics."""
import argparse
from pathlib import Path
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bindir', type=Path)
    parser.add_argument('library', type=Path)
    args = parser.parse_args()
    binary = args.bindir.resolve()
    library = args.library.resolve()
    checks = 0
    with tempfile.TemporaryDirectory(prefix='csim-physical-') as temporary:
        work = Path(temporary)

        def run(tool, *arguments, expected=0):
            nonlocal checks
            command = binary / tool
            if not command.is_file():
                command = command.with_suffix('.exe')
            result = subprocess.run([str(command), *map(str, arguments)], cwd=work,
                                    text=True, capture_output=True, timeout=30)
            checks += 1
            output = result.stdout + result.stderr
            assert result.returncode == expected, (tool, arguments, output)
            return output

        def compile_source(device, body):
            (work / 'test.pld').write_text(f'Name test;Device {device};\n{body}\n')
            run('cupl', '-jan', '-u', library, device, 'test.pld')

        def simulate(order, vectors, directives='', expected=0):
            (work / 'test.si').write_text(f'ORDER:{order};\nVECTORS:\n{vectors}\n{directives}\n')
            return run('csim', '-l', '-u', library, 'test', expected=expected)

        for device, input1, input2, out1, out2 in [
                ('p10l8', 2, 3, 12, 13), ('p10h8', 2, 3, 12, 13),
                ('p10p8', 2, 3, 12, 13),
                ('g16v8a', 2, 3, 19, 18), ('g22v10', 2, 3, 23, 22),
                ('v750c', 2, 3, 16, 17), ('f1502plcc44', 4, 5, 16, 17)]:
            print(f'Checking {device}', flush=True)
            compile_source(device, f'Pin {input1}=a;Pin {input2}=!b;Pin {out1}=y;Pin {out2}=!z;'
                           'y=a;z=b;')
            vectors = '00LL\n01LH\n10HL\n11HH'
            simulate('a,!b,y,!z', vectors)
            simulate(f'P{input1},P{input2},P{out1},P{out2}', vectors,
                     f'$SET P{input1}=1;\n$SET P{input2}=0;\n$SET P{out1}=H;\n$SET P{out2}=L;\n'
                     f'$OUT;\n$COMP P{input1}=P{input1}-1;\n$SET P{out1}=L;\n$OUT;')
            listing = (work / 'test.so').read_text()
            assert '!' not in listing, (device, listing)
            # An explicit inversion still refers to the opposite physical level.
            simulate(f'!P{input1},!P{input2},!P{out1},!P{out2}', vectors)
            # Alias fields use the same polarity and symbol resolution.
            (work / 'test.si').write_text(
                f'FIELD pads=[P{input1},P{input2},P{out1},P{out2}];ORDER:pads;\nVECTORS:\n{vectors}\n')
            run('csim', '-l', '-u', library, 'test')

        # A user signal named P2 wins over the physical pin fallback.
        compile_source('g22v10', 'Pin 2=a;Pin 3=P2;Pin 23=y;y=P2;')
        simulate('P2,a,y', '01L\n10H')

        # A registered ATF750C has a base physical PIN and a separate .d node.
        # Reading the latter would leak Q through the disabled output buffer.
        compile_source('v750c', 'Pin 1=clk;Pin 2=d;Pin 3=en;Pin 16=!q;'
                       'q.d=d;q.ck=clk;q.oe=en;')
        simulate('P1,P2,P3,P16', '001X\nC01H\nC11L\n010Z\nC00Z\n001H')
        output = simulate('P99999999999999999999', '0', expected=1)
        assert 'unknown symbol' in output.lower(), output

        # A fitter's numbered buried storage is not a physical P<n> pad.
        compile_source('f1502plcc44', 'Pin 2=clk;Pin 5=a;Pin 6=b;Pin 4=q;'
                       'PinNode 605=mid;mid.d=a;mid.ck=clk;q=mid # b;')
        output = simulate('P605', 'X', expected=1)
        assert 'unknown symbol' in output.lower(), output

        # A bidirectional physical pad can be driven while its buffer is off,
        # and pin feedback must see that externally supplied level.
        compile_source('g22v10', 'Pin 2=a;Pin 3=en;Pin 23=pad;Pin 22=seen;'
                       'pad=a;pad.oe=en;seen=pad;')
        simulate('P2,P3,P23,P22', '000L\n001H\n01LL\n11HH')
    print(f'{checks} physical-pin compiler/simulator checks passed')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
