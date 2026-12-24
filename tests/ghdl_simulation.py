#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Run a hand-written VHDL testbench with the bundled GHDL simulator.

    ghdl_simulation.py [--arch ARCH] GHDL

The design is a small registered PLD function with output enables; the
testbench reads its stimulus and expected levels from a text file, the
way FuseCraft's replay tests do. It is analyzed into two libraries,
elaborated and run (-e, -r and --elab-run), for VHDL-93 and VHDL-2008.
A wrong expectation must fail the run with the testbench's message.
The runs also write VCD files, whose hierarchy, declarations and values
are checked: the testbench's pins row by row, and a second design with
package, record, array, enumeration, integer, physical, real and
generate signals.
--arch runs one architecture of a universal macOS program.
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

DESIGN = '''library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
entity counter is
  generic (WIDTH : positive := 4);
  port (clk, reset, enable, oe : in std_logic;
        q : out std_logic_vector(WIDTH - 1 downto 0);
        parity : out std_logic);
end entity;
architecture logic of counter is
  signal count : unsigned(WIDTH - 1 downto 0);
begin
  process (clk, reset) begin
    if reset = '1' then
      count <= (others => '0');
    elsif rising_edge(clk) then
      if enable = '1' then count <= count + 1; end if;
    end if;
  end process;
  q <= std_logic_vector(count) when oe = '1' else (others => 'Z');
  process (count)
    variable p : std_logic;
  begin
    p := '0';
    for i in count'range loop p := p xor count(i); end loop;
    parity <= p;
  end process;
end architecture;
'''

BENCH = '''library ieee;
use ieee.std_logic_1164.all;
use std.textio.all;
library parts;
entity bench is
  generic (VECTORS : string := "vectors.txt");
end entity;
architecture test of bench is
  signal clk, reset, enable, oe, parity : std_logic := '0';
  signal q : std_logic_vector(3 downto 0);
begin
  dut: entity parts.counter port map (clk, reset, enable, oe, q, parity);
  q <= (others => 'H');  -- pull-ups on the output pins
  process
    file stimulus : text open read_mode is VECTORS;
    variable row, outrow : line;
    variable c : character;
    variable inputs : std_logic_vector(1 to 3);
    variable expected : string(1 to 5);
    variable count : natural := 0;
  begin
    while not endfile(stimulus) loop
      readline(stimulus, row);
      for i in inputs'range loop
        read(row, c);
        if c = '1' then inputs(i) := '1'; else inputs(i) := '0'; end if;
      end loop;
      read(row, c);
      read(row, expected);
      reset <= inputs(1); enable <= inputs(2); oe <= inputs(3);
      wait for 5 ns;
      clk <= '1';
      wait for 5 ns;
      clk <= '0';
      count := count + 1;
      write(outrow, string'("row "));
      write(outrow, count);
      write(outrow, ' ');
      for i in q'range loop
        write(outrow, std_logic'image(q(i))(2));
      end loop;
      write(outrow, std_logic'image(parity)(2));
      writeline(output, outrow);
      for i in 0 to 3 loop
        assert std_logic'image(q(3 - i))(2) = expected(i + 1)
          report "row " & integer'image(count) & " pin q" & integer'image(3 - i)
                 & " is " & std_logic'image(q(3 - i)) severity error;
      end loop;
      assert std_logic'image(parity)(2) = expected(5)
        report "row " & integer'image(count) & " parity" severity error;
    end loop;
    report "checked " & integer'image(count) & " rows";
    wait;
  end process;
end architecture;
'''


WAVES = '''library ieee;
use ieee.std_logic_1164.all;
package waves_pkg is
  type state_t is (idle, load, run, done);
  type pair_t is record
    valid : boolean;
    data : bit_vector(3 downto 0);
  end record;
  type bytes_t is array (0 to 1) of std_logic_vector(7 downto 0);
  signal heartbeat : bit := '0';
end package;

library ieee;
use ieee.std_logic_1164.all;
entity stage is
  port (d : in std_logic; q : out std_logic);
end entity;
architecture rtl of stage is
begin
  q <= not d after 1 ns;
end architecture;

library ieee;
use ieee.std_logic_1164.all;
use work.waves_pkg.all;
entity waves is
end entity;
architecture test of waves is
  component stage
    port (d : in std_logic; q : out std_logic);
  end component;
  signal state : state_t := idle;
  signal count : integer := -2;
  signal level : real := 0.5;
  signal pair : pair_t := (false, "0000");
  signal bytes : bytes_t := (others => (others => 'U'));
  signal chain : std_logic_vector(0 to 2) := "0UU";
  signal delay : time := 0 ns;
  signal Ready : boolean := false;
begin
  g: for i in 0 to 1 generate
    signal tap : std_logic;
    for all : stage use entity work.stage;
  begin
    s: stage port map (chain(i), tap);
    chain(i + 1) <= tap;
  end generate;
  process
  begin
    wait for 10 ns;
    state <= load; count <= 5; level <= -1.25; pair <= (true, "1010");
    bytes(1) <= x"A5"; heartbeat <= '1'; delay <= 3 ns; Ready <= true;
    wait for 10 ns;
    state <= done; count <= -1; chain(0) <= '1'; bytes(0) <= "01ZXWLH-";
    wait;
  end process;
end architecture;
'''

NS = {'fs': 10**6, 'ps': 10**3, 'ns': 1}


def read_vcd(path):
    """Declarations by full name and value changes by identifier code."""
    tokens = path.read_bytes().decode('ascii').split()
    scope, variables, changes = [], {}, {}
    scale = None
    i = tokens.index('$enddefinitions')
    header, body = tokens[:i], tokens[i + 2:]
    i = 0
    while i < len(header):
        end = header.index('$end', i)
        command, words = header[i], header[i + 1:end]
        if command == '$scope':
            assert words[0] == 'module' and len(words) == 2, words
            scope.append(words[1])
        elif command == '$upscope':
            scope.pop()
        elif command == '$timescale':
            assert words[0] == '1' and words[1] in NS, words
            scale = NS[words[1]]
        elif command == '$var':
            kind, width, code, *reference = words
            name = '.'.join(scope + [''.join(reference)])
            assert name not in variables, f'duplicate {name}'
            variables[name] = (kind, int(width), code)
            changes.setdefault(code, [])
        i = end + 1
    assert not scope and scale, 'unbalanced scopes or no timescale'
    widths = {code: (kind, width) for kind, width, code in variables.values()}
    now, i = None, 0
    while i < len(body):
        token = body[i]
        i += 1
        if token.startswith('#'):
            now = int(token[1:]) // scale  # in ns
            continue
        if token in ('$dumpvars', '$end'):
            continue
        if token[0] in 'br':
            value, code = token[1:], body[i]
            i += 1
        else:
            value, code = token[0], token[1:]
        kind, width = widths[code]
        if kind == 'real':
            value = float(value)
        else:
            assert len(value) == width and set(value) <= set('01xz'), (token, width)
        changes[code].append((now, value))
    return variables, changes


def value_at(vcd, name, time):
    variables, changes = vcd
    value = None
    for when, new in changes[variables[name][2]]:
        if when > time:
            break
        value = new
    return value


def check_bench_vcd(path, rows):
    """The testbench's pins and the counter's state after each clock."""
    vcd = read_vcd(path)
    declared = {name: kind_width[:2] for name, kind_width in vcd[0].items()}
    for name, kind_width in {'bench.clk': ('reg', 1), 'bench.q[3:0]': ('reg', 4),
                             'bench.parity': ('reg', 1), 'bench.dut.q[3:0]': ('reg', 4),
                             'bench.dut.count[3:0]': ('reg', 4)}.items():
        if declared.get(name) != kind_width:
            raise SystemExit(f'{path}: {name} is declared as {declared.get(name)}')
    count = 0
    for number, row in enumerate(rows, 1):
        reset, enable, q, parity = row[0], row[1], row[4:8], row[8]
        count = 0 if reset == '1' else (count + (enable == '1')) % 16
        # After the rising edge; the next row's inputs follow the falling one.
        time = 10 * number - 1
        got = (value_at(vcd, 'bench.q[3:0]', time), value_at(vcd, 'bench.parity', time),
               value_at(vcd, 'bench.dut.count[3:0]', time))
        want = (q.replace('H', '1'), parity, f'{count:04b}')
        if got != want:
            raise SystemExit(f'{path}: row {number} at {time} ns is {got}, not {want}')
    if value_at(vcd, 'bench.clk', 5) != '1' or value_at(vcd, 'bench.clk', 10) != '0':
        raise SystemExit(f'{path}: the clock does not toggle')


def check_waves_vcd(path):
    vcd = read_vcd(path)
    declared = {name: kind_width[:2] for name, kind_width in vcd[0].items()}
    want = {
        'waves_pkg.heartbeat': ('reg', 1), 'waves.state': ('reg', 2),
        'waves.count': ('integer', 32), 'waves.level': ('real', 64),
        'waves.pair.valid': ('reg', 1), 'waves.pair.data[3:0]': ('reg', 4),
        'waves.bytes(0)[7:0]': ('reg', 8), 'waves.bytes(1)[7:0]': ('reg', 8),
        'waves.chain[0:2]': ('reg', 3), 'waves.delay': ('integer', 64),
        'waves.Ready': ('reg', 1),
        'waves.g(0).tap': ('reg', 1), 'waves.g(0).s.d': ('reg', 1), 'waves.g(0).s.q': ('reg', 1),
        'waves.g(1).tap': ('reg', 1), 'waves.g(1).s.d': ('reg', 1), 'waves.g(1).s.q': ('reg', 1),
    }
    if declared != want:
        raise SystemExit(f'{path}: unexpected declarations {sorted(declared.items())}')
    ones = '1' * 32
    for time, name, value in [
            (0, 'waves.state', '00'), (0, 'waves.count', ones[:-1] + '0'), (0, 'waves.level', 0.5),
            (0, 'waves.pair.valid', '0'), (0, 'waves.bytes(0)[7:0]', 'xxxxxxxx'),
            (0, 'waves.chain[0:2]', '0xx'), (0, 'waves.Ready', '0'), (0, 'waves.delay', '0' * 64),
            (2, 'waves.chain[0:2]', '010'), (2, 'waves.g(1).s.q', '0'),
            (10, 'waves.state', '01'), (10, 'waves.count', f'{5:032b}'), (10, 'waves.level', -1.25),
            (10, 'waves.pair.valid', '1'), (10, 'waves.pair.data[3:0]', '1010'),
            (10, 'waves.bytes(1)[7:0]', '10100101'), (10, 'waves_pkg.heartbeat', '1'),
            (10, 'waves.delay', f'{3 * 10**6:064b}'), (10, 'waves.Ready', '1'),
            (20, 'waves.state', '11'), (20, 'waves.count', ones), (20, 'waves.chain[0:2]', '110'),
            (20, 'waves.bytes(0)[7:0]', '01zxx01x'), (21, 'waves.chain[0:2]', '100'),
            (22, 'waves.chain[0:2]', '101'), (22, 'waves.g(1).tap', '1')]:
        got = value_at(vcd, name, time)
        if got != value:
            raise SystemExit(f'{path}: {name} at {time} ns is {got!r}, not {value!r}')


def vectors():
    """Rows of reset, enable, oe, then q and parity after the clock."""
    rows, count = [], 0
    plan = ['100', '011', '011', '011', '001', '010', '011', '000', '011'] + ['011'] * 13 + ['111']
    for reset, enable, oe in plan:
        count = 0 if reset == '1' else (count + (enable == '1')) % 16
        q = f'{count:04b}' if oe == '1' else 'HHHH'
        rows.append(f'{reset}{enable}{oe} {q}{bin(count).count("1") % 2}')
    return rows


def run(ghdl, *args, cwd, expected=0):
    result = subprocess.run([*ghdl, *args], cwd=cwd, capture_output=True, text=True, timeout=120)
    output = result.stdout + result.stderr
    if (result.returncode == 0) != (expected == 0):
        raise SystemExit(f'ghdl {" ".join(args)}: exit {result.returncode}\n{output[-3000:]}')
    return result.stdout, output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--arch')
    parser.add_argument('ghdl', type=Path)
    args = parser.parse_args()
    ghdl = [str(args.ghdl.resolve())]
    if args.arch:
        ghdl = ['arch', '-' + args.arch] + ghdl
    rows = vectors()
    want = [f'row {i} {row[4:]}' for i, row in enumerate(rows, 1)]
    with tempfile.TemporaryDirectory(prefix='fusecraft ghdl simulation ') as temporary:
        for standard in ('93', '08'):
            root = Path(temporary) / standard
            (root / 'parts').mkdir(parents=True)
            (root / 'counter.vhd').write_text(DESIGN)
            (root / 'bench.vhd').write_text(BENCH)
            (root / 'vectors.txt').write_text('\n'.join(rows) + '\n')
            bad = rows[:]
            bad[6] = bad[6][:4] + ('1' if bad[6][4] == '0' else '0') + bad[6][5:]
            (root / 'bad.txt').write_text('\n'.join(bad) + '\n')
            std = '--std=' + standard
            run(ghdl, '-a', std, '--work=parts', '--workdir=parts', 'counter.vhd', cwd=root)
            run(ghdl, '-a', std, '-Pparts', 'bench.vhd', cwd=root)
            run(ghdl, '-e', std, '-Pparts', 'bench', cwd=root)
            for command in (['-r', std, '-Pparts', 'bench', '--assert-level=error'],
                            ['--elab-run', std, '-Pparts', 'bench', '--assert-level=error']):
                waveform = root / f'bench{command[0]}.vcd'
                stdout, output = run(ghdl, *command, '--vcd=' + waveform.name, cwd=root)
                lines = [line for line in stdout.splitlines() if line.startswith('row ')]
                if lines != want or f'checked {len(rows)} rows' not in output:
                    raise SystemExit(f'{standard} {command[0]}: unexpected output\n{output}')
                check_bench_vcd(waveform, rows)
            # A generic override selects the wrong expectations.
            _, output = run(ghdl, '--elab-run', std, '-Pparts', 'bench', '-gVECTORS=bad.txt',
                            '--assert-level=error', cwd=root, expected=1)
            if 'row 7 pin q3' not in output:
                raise SystemExit(f'{standard}: the failed check was not reported\n{output}')
            # Without an assertion level the run completes and reports.
            _, output = run(ghdl, '--elab-run', std, '-Pparts', 'bench', '-gVECTORS=bad.txt',
                            cwd=root)
            if 'row 7 pin q3' not in output or f'checked {len(rows)} rows' not in output:
                raise SystemExit(f'{standard}: the run did not continue after an error\n{output}')
            (root / 'waves.vhd').write_text(WAVES)
            run(ghdl, '-a', std, 'waves.vhd', cwd=root)
            run(ghdl, '--elab-run', std, 'waves', '--vcd=waves.vcd', cwd=root)
            check_waves_vcd(root / 'waves.vcd')
            _, output = run(ghdl, '--elab-run', std, 'waves', '--vcd=missing/waves.vcd',
                            cwd=root, expected=1)
            if 'vcd: cannot open' not in output:
                raise SystemExit(f'{standard}: an unwritable VCD file was not reported\n{output}')
            print(f'VHDL-{standard}: {len(rows)} rows simulated, waveforms checked', flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
