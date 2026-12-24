#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""VHDL signals spelled like the nets GHDL creates for itself.

Upstream GHDL names its own nets n<N>, or <prefix>_n<N> for the output of
a component instance <prefix>, and writes them into the Verilog netlist
without checking them against the design's names. A VHDL signal n2, or
a_n2 next to an instance labeled a, was then declared twice and tied to
an unrelated net, and Yosys reported conflicting drivers. The bundled
runtime (packaging/ghdl/names.patch) writes its nets as _n<N> and
<prefix>__n<N> in Verilog, spellings no VHDL basic identifier has.

The test checks that GHDL's Verilog declares each net once and that its
VHDL output keeps GHDL's own spelling, then compiles the design with
cupl --top for a GAL22V10 and simulates the source and the JEDEC map
with csim over every input combination.

Exit status 77 (skipped) without GHDL or Yosys.
"""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

SOURCE = '''library ieee; use ieee.std_logic_1164.all;
entity net_xor is port (x, y : in std_logic; q : out std_logic); end entity;
architecture rtl of net_xor is begin q <= x xor y; end architecture;

library ieee; use ieee.std_logic_1164.all;
entity net_names is
  port (b, c, d, e : in std_logic; w, x, y, z : out std_logic);
end entity;
architecture rtl of net_names is
  component net_xor is port (x, y : in std_logic; q : out std_logic); end component;
  signal n1, n2, n3, n4, n5, n6 : std_logic;
  signal t, a_n1, a_n2, a_n3, a_n4, a_n5, a_n6 : std_logic;
begin
  n1 <= b and c; n2 <= d or e;
  -- GHDL names the net of this instance's output a_n<N>.
  a: net_xor port map (n2, e, t);
  n3 <= n1 xor n2; n4 <= not n3;
  n5 <= (b and not d) or (c and e); n6 <= n5 and n4;
  a_n1 <= t or b; a_n2 <= a_n1 and not c; a_n3 <= a_n2 xor n6;
  a_n4 <= not a_n3; a_n5 <= a_n4 and d; a_n6 <= a_n5 or n1;
  w <= n6 or (b and c and d); x <= n3 and (c or not e);
  y <= a_n3; z <= a_n6;
end architecture;
'''

PINS = {'b': 2, 'c': 3, 'd': 4, 'e': 5, 'w': 23, 'x': 22, 'y': 21, 'z': 20}


def model(b, c, d, e):
    n1 = b & c
    n2 = d | e
    n3 = n1 ^ n2
    n4 = 1 - n3
    n5 = (b & (1 - d)) | (c & e)
    n6 = n5 & n4
    t = n2 ^ e
    a_n3 = ((t | b) & (1 - c)) ^ n6
    a_n6 = ((1 - a_n3) & d) | n1
    return n6 | (b & c & d), n3 & (c | (1 - e)), a_n3, a_n6


def run(args, cwd):
    result = subprocess.run([str(arg) for arg in args], cwd=cwd,
                            capture_output=True, text=True, timeout=120)
    output = result.stdout + result.stderr
    assert result.returncode == 0, (args, result.returncode, output[-10000:])
    return result.stdout


def declarations(netlist):
    """Wire and reg names declared in each module of a Verilog netlist."""
    modules = {}
    for module in re.split(r'(?m)^module ', netlist)[1:]:
        name = module.split(None, 1)[0].split('(')[0]
        names = re.findall(r'(?m)^\s*(?:\(\*.*?\*\)\s*)?(?:wire|reg)\b\s*(?:\[[^\]]*\]\s*)?'
                           r'(\\\S+|[A-Za-z_]\w*)', module)
        modules[name] = names
    return modules


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bin', required=True, type=Path)
    parser.add_argument('--library', required=True, type=Path)
    parser.add_argument('--yosys', default=os.environ.get('FUSECRAFT_YOSYS') or shutil.which('yosys'))
    parser.add_argument('--ghdl', default=os.environ.get('FUSECRAFT_GHDL'))
    args = parser.parse_args()
    if not args.yosys or not args.ghdl:
        print('VHDL net names need --ghdl or FUSECRAFT_GHDL selecting the FuseCraft runtime, and Yosys')
        return 77
    suffix = '.exe' if os.name == 'nt' else ''
    cupl = args.bin.resolve() / ('cupl' + suffix)
    csim = args.bin.resolve() / ('csim' + suffix)
    library = args.library.resolve()
    with tempfile.TemporaryDirectory(prefix='fusecraft net names ') as directory:
        root = Path(directory)
        source = root / 'net_names.vhd'
        source.write_text(SOURCE)

        netlist = run([args.ghdl, '--synth', '--std=08', '--out=verilog', source.name,
                       '-e', 'net_names'], root)
        modules = declarations(netlist)
        assert len(modules) == 2 and 'net_names' in modules, netlist
        users = {'n1', 'n2', 'n3', 'n4', 'n5', 'n6', 't',
                 'a_n1', 'a_n2', 'a_n3', 'a_n4', 'a_n5', 'a_n6'}
        top = modules['net_names']
        assert users <= set(top), (sorted(top), netlist)
        repeated = [name for name, count in Counter(top).items() if count > 1]
        assert not repeated, (repeated, netlist)
        own = [name for name in top if name not in users]
        assert own and all(re.fullmatch(r'_n\d+|a__n\d+', name) for name in own), (own, netlist)
        assert any(name.startswith('a__n') for name in own), (own, netlist)
        for name, names in modules.items():
            assert len(names) == len(set(names)), (name, names)

        # GHDL's VHDL writer keeps its own spelling: a VHDL identifier
        # cannot start with an underscore.
        vhdl = run([args.ghdl, '--synth', '--std=08', '--out=vhdl', source.name,
                    '-e', 'net_names'], root)
        assert not re.search(r'(?<![\w\\])_n\d|__n\d', vhdl), vhdl

        source.with_suffix('.pins').write_text(''.join(f'{n} : {p}\n' for n, p in PINS.items()))
        run([cupl, '-ja', '-u', '--yosys', args.yosys, '--ghdl', args.ghdl,
             '--top', 'net_names', library, 'g22v10', source], root)
        assert source.with_suffix('.jed').is_file()
        mapping = json.loads(source.with_suffix('.rtlmap').read_text())
        assert {s['name']: s['pin'] for s in mapping['signals'] if not s['internal']} == PINS, mapping

        order = list(PINS.values())
        vectors = []
        for value in range(16):
            inputs = [(value >> bit) & 1 for bit in (3, 2, 1, 0)]
            outputs = model(*inputs)
            vectors.append(''.join(map(str, inputs)) + ''.join('LH'[v] for v in outputs))
        si = 'ORDER: ' + ','.join(f'P{pin}' for pin in order) + ';\nVECTORS:\n' + '\n'.join(vectors) + '\n'
        stem = source.with_suffix('')
        source.with_suffix('.si').write_text(si)
        run([csim, '-l', '-u', library, stem], root)
        for extension in ('.abs', '.vhd', '.pld', '.synth'):
            source.with_suffix(extension).unlink(missing_ok=True)
        source.with_suffix('.si').write_text(si)
        run([csim, '-fl', '-u', library, 'g22v10', stem], root)
        print(f'Verified unique GHDL net names ({len(own)} of its own) and {len(vectors)} vectors '
              'through ABS and JEDEC simulation')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
