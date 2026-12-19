#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Run a hand-written VHDL testbench with the bundled GHDL simulator.

    ghdl_simulation.py [--arch ARCH] GHDL

The design is a small registered PLD function with output enables; the
testbench reads its stimulus and expected levels from a text file, the
way LinCUPL's replay tests do. It is analyzed into two libraries,
elaborated and run (-e, -r and --elab-run), for VHDL-93 and VHDL-2008.
A wrong expectation must fail the run with the testbench's message.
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
    with tempfile.TemporaryDirectory(prefix='lincupl ghdl simulation ') as temporary:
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
                stdout, output = run(ghdl, *command, cwd=root)
                lines = [line for line in stdout.splitlines() if line.startswith('row ')]
                if lines != want or f'checked {len(rows)} rows' not in output:
                    raise SystemExit(f'{standard} {command[0]}: unexpected output\n{output}')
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
            print(f'VHDL-{standard}: {len(rows)} rows simulated', flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
