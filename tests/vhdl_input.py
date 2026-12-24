#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check native VHDL synthesis against source, ABS and JEDEC simulation."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

import ghdl_simulator


def run(args, cwd, expected=0):
    result = subprocess.run([str(arg) for arg in args], cwd=cwd,
                            capture_output=True, text=True, timeout=90)
    output = result.stdout + result.stderr
    assert result.returncode == expected, (args, result.returncode, output[-10000:])
    return output


COUNTER = '''library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
entity rtl_top is
  generic (WIDTH : positive := 4);
  port (clk, reset : in std_logic;
        count : out unsigned(WIDTH-1 downto 0));
end entity;
architecture rtl of rtl_top is
  signal q : unsigned(WIDTH-1 downto 0);
begin
  count <= q;
  process(clk) begin
    if rising_edge(clk) then
      if reset = '1' then q <= (others => '0');
      else q <= q + 1; end if;
    end if;
  end process;
end architecture;
'''

TESTBENCH = '''library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
entity tb is end entity;
architecture sim of tb is
  signal clk : std_logic := '0';
  signal reset : std_logic := '1';
  signal count : unsigned(3 downto 0);
begin
  dut: entity work.rtl_top port map (clk, reset, count);
  process begin
    for i in 0 to 23 loop
      clk <= '0';
      if i = 0 or i = 19 then reset <= '1'; else reset <= '0'; end if;
      wait for 5 ns; clk <= '1'; wait for 5 ns;
      report "TRACE " & std_logic'image(reset) & " " & integer'image(to_integer(count));
    end loop;
    wait;
  end process;
end architecture;
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bin', required=True, type=Path)
    parser.add_argument('--library', required=True, type=Path)
    parser.add_argument('--yosys', default=os.environ.get('FUSECRAFT_YOSYS') or shutil.which('yosys'))
    parser.add_argument('--ghdl', default=os.environ.get('FUSECRAFT_GHDL'))
    parser.add_argument('--reference-ghdl',
                        help='GHDL for source simulation; by default --ghdl when it simulates')
    args = parser.parse_args()
    if not args.yosys or not args.ghdl:
        print('VHDL regression needs --ghdl or FUSECRAFT_GHDL selecting the metadata runtime, and Yosys')
        return 77
    if not args.reference_ghdl and ghdl_simulator.simulates(args.ghdl):
        args.reference_ghdl = args.ghdl
    suffix = '.exe' if os.name == 'nt' else ''
    cupl = args.bin.resolve() / ('cupl' + suffix)
    csim = args.bin.resolve() / ('csim' + suffix)
    library = args.library.resolve()
    with tempfile.TemporaryDirectory(prefix='fusecraft vhdl ') as directory:
        root = Path(directory)
        checks = 0

        def compile_design(stem, device, source, pins, extra=(), error=None,
                           extension='.vhd', top='rtl_top'):
            nonlocal checks
            path = root / (stem + extension)
            path.write_text(source)
            sentinel = path.with_suffix('.pld')
            sentinel.write_text('Unrelated CUPL source; preserve it.\n')
            path.with_suffix('.pins').write_text(''.join(f'{name} : {pin}\n' for name, pin in pins.items()))
            command = [cupl, '-ja', '-u', '--yosys', args.yosys, '--ghdl', args.ghdl]
            if top is not None:
                command += ['--top', top]
            command += [*extra, library, device, path]
            result = subprocess.run([str(a) for a in command], cwd=root,
                                    capture_output=True, text=True, timeout=90)
            output = result.stdout + result.stderr
            assert sentinel.read_text() == 'Unrelated CUPL source; preserve it.\n'
            if error:
                assert result.returncode != 0 and error.lower() in output.lower(), (error, output[-10000:])
                assert not path.with_suffix('.jed').exists()
                checks += 1
                return path
            assert result.returncode == 0, output[-10000:]
            assert path.with_suffix('.jed').is_file()
            mapping = json.loads(path.with_suffix('.rtlmap').read_text())
            assert {s['name']: s['pin'] for s in mapping['signals'] if not s['internal']} == {
                name.lower(): pin for name, pin in pins.items()}, mapping
            assert path.with_suffix('.synth').is_file()
            checks += 1
            return path

        def simulate(path, device, order, vectors):
            nonlocal checks
            mapping = json.loads(path.with_suffix('.rtlmap').read_text())
            top_pins = {s['pin'] for s in mapping['signals'] if not s['internal']}
            assert top_pins <= set(order)
            columns = [i for i, pin in enumerate(order) if pin in top_pins]
            assert all(len(vector) == len(order) for vector in vectors)
            path.with_suffix('.si').write_text(
                'ORDER: ' + ','.join(f'P{order[i]}' for i in columns) + ';\nVECTORS:\n' +
                '\n'.join(''.join(vector[i] for i in columns) for vector in vectors) + '\n')
            run([csim, '-l', '-u', library, path.with_suffix('')], root)
            for extension in ('.abs', path.suffix, '.pld', '.synth'):
                path.with_suffix(extension).unlink(missing_ok=True)
            path.with_suffix('.si').write_text(
                'ORDER: ' + ','.join(f'P{pin}' for pin in order) + ';\nVECTORS:\n' +
                '\n'.join(vectors) + '\n')
            run([csim, '-fl', '-u', library, device, path.with_suffix('')], root)
            checks += 2

        (root / 'reference.vhd').write_text(COUNTER)
        (root / 'tb.vhd').write_text(TESTBENCH)
        traces = []
        count = 0
        for i in range(24):
            reset = i in (0, 19)
            count = 0 if reset else (count + 1) % 16
            traces.append((str(int(reset)), f'{count:04b}'))
        if args.reference_ghdl:
            run([args.reference_ghdl, '-a', '--std=08', 'reference.vhd', 'tb.vhd'], root)
            trace_output = run([args.reference_ghdl, '--elab-run', '--std=08', 'tb', '--stop-time=250ns'], root)
            observed = []
            for line in trace_output.splitlines():
                if 'TRACE ' in line:
                    reset, value = line.split('TRACE ', 1)[1].split()
                    observed.append((reset.strip("'"), f'{int(value):04b}'))
            assert observed == traces, trace_output
        for device, clock, reset, outputs, oe in (
                ('g22v10', 1, 2, [23, 22, 21, 20], None),
                ('g16v8', 1, 2, [19, 18, 17, 16], 11),
                ('g20v8', 1, 2, [22, 21, 20, 19], 13),
                ('g22v10lcc', 2, 3, [17, 18, 19, 20], None),
                ('g20v8lcc', 2, 3, [18, 19, 20, 21], 16)):
            pins = {'CLK': clock, 'Reset': reset, **{f'Count[{i}]': p for i, p in enumerate(outputs)}}
            path = compile_design(device, device, COUNTER, pins, top='RTL_TOP')
            simulate(path, device, [clock, reset] + ([oe] if oe else []) + list(reversed(outputs)),
                     ['C' + r + ('0' if oe else '') + value.translate(str.maketrans('01', 'LH'))
                      for r, value in traces])

        internal = COUNTER.replace('count : out unsigned(WIDTH-1 downto 0)', 'y : out std_logic').replace(
            'count <= q;', "y <= '1' when q = 3 else '0';")
        for device, clock, reset, output in (
                ('f1502ispplcc44', 43, 1, 16), ('f1504ispplcc44', 43, 1, 16),
                ('f1508ispplcc84', 83, 1, 16), ('xc9536xlpc44', 5, 2, 19)):
            path = compile_design(device, device, internal, {'clk': clock, 'reset': reset, 'y': output})
            simulate(path, device, [clock, reset, output],
                     ['C' + r + ('H' if int(value, 2) == 3 else 'L') for r, value in traces])

        math_source = Path(__file__).with_name('vhdl_math_real.vhd').read_text()
        math_pins = {**{f'a[{8+i}]': 2+i for i in range(4)},
                     **{f'y[{11-i}]': 23-i for i in range(4)}}
        path = compile_design('math_real', 'g22v10', math_source, math_pins)
        simulate(path, 'g22v10', [2, 3, 4, 5, 23, 22, 21, 20],
                 [f'{value:04b}' + f'{value:04b}'.translate(str.maketrans('01', 'LH'))
                  for value in range(16)])

        # Generic-dependent ascending bounds and descending nonzero bounds
        # must remain the physical constraint identities after normalization.
        ranges = '''library ieee; use ieee.std_logic_1164.all;
entity rtl_top is
  generic (BASE : natural := 0; WIDTH : positive := 1);
  port (a : in std_logic_vector(BASE to BASE+(WIDTH-1));
        y : out std_logic_vector(BASE+(WIDTH-1) downto BASE));
end entity;
architecture rtl of rtl_top is begin y <= not a; end architecture;
'''
        pins = {'a[7]': 2, 'a[8]': 3, 'a[9]': 4,
                'y[9]': 23, 'y[8]': 22, 'y[7]': 21}
        path = compile_design("range's $indices", 'g22v10', ranges, pins,
                              ['--generic', 'BASE=7', '--generic', 'WIDTH=3', '--architecture', 'RTL'],
                              extension='.VHDL')
        vectors = [f'{value:03b}' + ''.join('L' if c == '1' else 'H' for c in f'{value:03b}')
                   for value in range(8)]
        simulate(path, 'g22v10', list(pins.values()), vectors)
        path = compile_design('one_bit_vector', 'g22v10', ranges,
                              {'a[7]': 2, 'y[7]': 23}, ['--generic', 'BASE=7'])
        simulate(path, 'g22v10', [2, 23], ['0H', '1L'])

        # The array contains only two bits even when its indices approach
        # the signed VHDL index limits. Preserve those indices in EDIF too.
        base = 2147483646
        pins = {f'a[{base}]': 2, f'a[{base+1}]': 3,
                f'y[{base+1}]': 23, f'y[{base}]': 22}
        path = compile_design('large_indices', 'g22v10', ranges, pins,
                              ['--generic', f'BASE={base}', '--generic', 'WIDTH=2'])
        simulate(path, 'g22v10', list(pins.values()), ['00HH', '01HL', '10LH', '11LL'])
        negative = '''package types is type bits is array(integer range <>) of bit; end;
use work.types.all;
entity rtl_top is port(a: in bits(-2147483648 to -2147483647);
                      y: out bits(-2147483647 downto -2147483648)); end;
architecture rtl of rtl_top is begin y <= not a; end;
'''
        pins = {'a[-2147483648]': 2, 'a[-2147483647]': 3,
                'y[-2147483647]': 23, 'y[-2147483648]': 22}
        path = compile_design('negative_indices', 'g22v10', negative, pins)
        simulate(path, 'g22v10', list(pins.values()), ['00HH', '01HL', '10LH', '11LL'])

        # A basic VHDL identifier can also be a reserved Verilog keyword.
        keywords = '''entity rtl_top is port (input : in bit; output : out bit); end;
architecture rtl of rtl_top is begin output <= not input; end;
'''
        path = compile_design('keywords', 'g22v10', keywords, {'input': 2, 'output': 23}, top=None)
        simulate(path, 'g22v10', [2, 23], ['0H', '1L'])
        # GHDL writes names as the source spells them; the wrapper must
        # connect to that spelling, while the pins stay case-insensitive.
        mixed = '''entity Mixed_Top is port (A : in bit_vector(1 downto 0); Data_Out : out bit); end;
architecture rtl of Mixed_Top is begin Data_Out <= A(1) and not A(0); end;
'''
        path = compile_design('mixed_case', 'g22v10', mixed,
                              {'A[1]': 2, 'a[0]': 3, 'DATA_OUT': 23}, top='mixed_top')
        simulate(path, 'g22v10', [2, 3, 23], ['00L', '01L', '10H', '11L'])
        pal = '''entity rtl_top is port (a, b : in bit; y : out bit); end;
architecture rtl of rtl_top is begin y <= a and not b; end;
'''
        path = compile_design('pal', 'p10l8', pal, {'a': 2, 'b': 3, 'y': 12},
                              ['--vhdl-standard', '93'])
        simulate(path, 'p10l8', [2, 3, 12], ['00L', '01L', '10H', '11L'])

        # Dependency libraries are analyzed in their declared order. Generic
        # package constants and an additional entity feed the primary source.
        package = root / "package's $sizes.vhd"
        package.write_text('package sizes is constant BITS : positive := 3; end package;\n')
        leaf = root / 'invert.vhd'
        leaf.write_text('library ieee; use ieee.std_logic_1164.all; library parts; use parts.sizes.all;\n'
                        'entity invert is port(a: in std_logic_vector(BITS-1 downto 0);'
                        ' y: out std_logic_vector(BITS-1 downto 0)); end;\n'
                        'architecture rtl of invert is begin y <= not a; end;\n')
        multiple = '''library ieee; use ieee.std_logic_1164.all;
library parts; use parts.sizes.all;
entity rtl_top is port(a: in std_logic_vector(BITS-1 downto 0);
                     y: out std_logic_vector(BITS-1 downto 0)); end;
architecture rtl of rtl_top is begin
  child: entity work.invert port map(a, y);
end;
'''
        pins = {'a[2]': 2, 'a[1]': 3, 'a[0]': 4, 'y[2]': 23, 'y[1]': 22, 'y[0]': 21}
        path = compile_design('libraries', 'g22v10', multiple, pins,
                              ['--library-source', f'PARTS={package}', '--source', leaf,
                               '--work-library', 'Design'])
        simulate(path, 'g22v10', list(pins.values()), vectors)

        # VHDL tristate outputs use the same explicit output-enable mapping.
        tristate = '''library ieee; use ieee.std_logic_1164.all;
entity rtl_top is port (a, enable: in std_logic; y: out std_logic); end;
architecture rtl of rtl_top is begin y <= a when enable='1' else 'Z'; end;
'''
        path = compile_design('tristate', 'g22v10', tristate, {'a': 2, 'enable': 3, 'y': 23})
        simulate(path, 'g22v10', [2, 3, 23], ['00Z', '10Z', '01L', '11H'])
        feedback = '''library ieee; use ieee.std_logic_1164.all;
entity rtl_top is port(a, enable: in std_logic;
                      pad: inout std_logic_vector(7 downto 7); seen: out std_logic); end;
architecture rtl of rtl_top is begin
  pad(7) <= a when enable='1' else 'Z';
  seen <= not pad(7);
end;
'''
        path = compile_design('pin_feedback', 'g22v10', feedback,
                              {'a': 2, 'enable': 3, 'pad[7]': 23, 'seen': 22})
        simulate(path, 'g22v10', [2, 3, 23, 22], ['000H', '001L', '01LH', '11HL'])

        pins = {'clk': 1, 'reset': 2, **{f'count[{i}]': 23-i for i in range(4)}}
        compile_design('falling', 'g22v10', COUNTER.replace('rising_edge', 'falling_edge'),
                       pins, error='rising-edge clock')
        compile_design('wrongclock', 'g22v10', COUNTER, {**pins, 'clk': 3}, error='rising-edge clock')
        compile_design('initialized', 'g22v10', COUNTER.replace(
            'signal q : unsigned(WIDTH-1 downto 0);',
            "signal q : unsigned(WIDTH-1 downto 0) := (others => '0');"), pins, error='init')
        async_counter = COUNTER.replace('process(clk)', 'process(clk, reset)').replace(
            "if rising_edge(clk) then\n      if reset = '1' then q <= (others => '0');\n      else q <= q + 1; end if;",
            "if reset = '1' then q <= (others => '0');\n    elsif rising_edge(clk) then q <= q + 1;")
        path = compile_design('async_reset', 'g22v10', async_counter, pins)
        simulate(path, 'g22v10', [1, 2, 20, 21, 22, 23],
                 ['C' + r + value.translate(str.maketrans('01', 'LH')) for r, value in traces])
        compile_design('v8_async', 'g16v8', async_counter,
                       {**pins, **{f'count[{i}]': 19-i for i in range(4)}},
                       error='unsupported asynchronous reset')
        for stem, extra, error in (
                ('bad_standard', ['--vhdl-standard', '87'], 'must be 93 or 08'),
                ('bad_macro', ['--define', 'WIDTH=4'], 'only to Verilog'),
                ('bad_include', ['--include', root], 'only to Verilog'),
                ('mixed_source', ['--source', 'other.v'], 'cannot mix'),
                ('duplicate_generic', ['--generic', 'WIDTH=4', '--generic', 'width=3'],
                 'unique regardless of case'),
                ('bad_generic', ['--generic', 'WIDTH'], 'NAME=VALUE')):
            compile_design(stem, 'g22v10', COUNTER, pins, extra, error=error)
        record = '''package types is type pair is record a,b: bit; end record; end;
use work.types.all;
entity rtl_top is port(a: in pair; y: out bit); end;
architecture rtl of rtl_top is begin y <= a.a and a.b; end;
'''
        compile_design('record_ports', 'g22v10', record, {'a[0]': 2, 'a[1]': 3, 'y': 23},
                       error='unsupported VHDL port type')
        unknown = '''library ieee; use ieee.std_logic_1164.all;
entity rtl_top is port(y: out std_logic); end;
architecture rtl of rtl_top is begin y <= 'X'; end;
'''
        compile_design('unknown', 'g22v10', unknown, {'y': 23}, error='Exporting x-bit')
        print(f'Verified {checks} VHDL compilation, metadata, ABS and JEDEC checks')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
