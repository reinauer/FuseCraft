#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""csim and jedsim agree on a clock pin read as data, on latches built
from gates and on pulses of an active-low clock.

Hand-written GAL22V10 designs, compiled with cupl, run through csim
(the design), csim -f (the fuse map) and jedsim (the fuse map):

  clock   q.d = clk and r.d = !clk & a: at the rising edge a register
          stores what its data was with the clock still low, the level
          before the edge, both for a C pulse and for a vector that
          takes the clock from 0 to 1 (in csim before, the latter saw it
          high, and so did every transition of jedsim).
  hold    c = en & clk # c & en sets while the clock is high; e = !clk
          & c # c & e, enabled by c, reads its own pin, which floated
          until c enabled it. While the clock is high e holds an
          unknown level; once it is low again e is 1. A latch that holds
          an unknown level is stable: X, not an unstable output (csim
          stopped at it).
  latch   l = d & g # l & !g # d & l: a gate latch closed before it was
          written is X, stable, until g opens it.
  ring    r = !r & en oscillates while en is 1: unstable in both.
  pulse   pin 1 = !clk, c = clk: a K pulse of the variable is a pulse
          high of the pin and ends with clk at 1, a C pulse at 0 (csim
          left the pin at the level of the pulse).

jedsim --project --validate round-trips the clock and hold designs: the
test vectors jedsim writes pass csim -f on the rebuilt map.

Usage: csim_jedsim_agree.py <bindir>
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HEADER = ('Name {name}; Partno x; Date x; Revision 1; Designer x; Company x; '
          'Assembly x; Location x;\nDevice g22v10;\n')

DESIGNS = {
    'clock': ('pin 1 = clk; pin 2 = a; pin 23 = q; pin 22 = r;\n'
              'q.d = clk;\nr.d = !clk & a;\nq.ar = \'b\'0; q.sp = \'b\'0;\n',
              'clk, a, q, r',
              # vector, expected outputs, jedsim command
              [('0 1 * *', 'L L'),
               ('C 1 * *', 'L H'),
               ('0 0 * *', 'L H'),
               ('C 0 * *', 'L L'),
               ('0 1 * *', 'L L'),
               ('1 1 * *', 'L H'),
               ('0 0 * *', 'L H'),
               ('1 0 * *', 'L L')]),
    'hold': ('pin 1 = clk; pin 2 = en; pin 23 = c; pin 22 = e; pin 21 = q;\n'
             'c = en & clk # c & en;\ne = !clk & c # c & e;\ne.oe = c;\nq.d = en;\n'
             'q.ar = \'b\'0; q.sp = \'b\'0;\n',
             'clk, en, c, e, q',
             [('0 0 * * *', 'L Z L'),
              ('C 1 * * *', 'H H H'),
              ('0 1 * * *', 'H H H'),
              ('1 1 * * *', 'H H H'),
              ('0 0 * * *', 'L Z H')]),
    'latch': ('pin 2 = d; pin 3 = g; pin 23 = l;\nl = d & g # l & !g # d & l;\n',
              'd, g, l',
              [('0 0 *', 'X'),
               ('1 0 *', 'X'),
               ('1 1 *', 'H'),
               ('0 0 *', 'H'),
               ('0 1 *', 'L')]),
    'pulse': ('pin 1 = !clk; pin 2 = d; pin 23 = c; pin 21 = q;\nc = clk;\nq.d = d;\n'
              'q.ar = \'b\'0; q.sp = \'b\'0;\n',
              'clk, d, c, q',
              [('1 0 * *', 'H L'),
               ('K 1 * *', 'H H'),
               ('1 0 * *', 'H H'),
               ('C 0 * *', 'L L'),
               ('0 1 * *', 'L L')]),
}


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='csim-jedsim-agree-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected_rc=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=300)
            out = p.stdout + p.stderr
            assert expected_rc is None or p.returncode == expected_rc, (work.name, tool, args, out)
            checks += 1
            return out

        def compile_design(name, body, order, vectors):
            work = root / name
            work.mkdir()
            (work / f'{name}.pld').write_text(HEADER.format(name=name) + body)
            si = HEADER.format(name=name) + f'ORDER: {order};\nVECTORS:\n'
            for vector, expected in vectors:
                inputs = vector.split()[:-len(expected.split())]
                si += ' '.join(inputs + expected.split()) + '\n'
            (work / f'{name}.si').write_text(si)
            run('cupl', ['-jaxf', f'{name}.pld'], work)
            return work

        for name, (body, order, vectors) in DESIGNS.items():
            work = compile_design(name, body, order, vectors)
            for flags in ('-l', '-fl'):
                out = run('csim', [flags, name], work)
                assert 'unstable' not in out and 'user expected' not in out, (name, flags, out)
            # jedsim takes the same vectors in its own columns, as pin
            # levels: those of the active-low clk of 'pulse' inverted
            columns = re.search(r'^columns: (.*)$', run('jedsim', ['-e', 'help', f'{name}.jed'], work), re.M)
            columns = [c.replace('(out)', '') for c in columns.group(1).split()]
            names = [n.strip() for n in order.split(',')]
            invert = str.maketrans('01CKHL', '10KCLH') if name == 'pulse' else None
            commands = []
            for vector, expected in vectors:
                values = dict(zip(names, vector.split()[:-len(expected.split())] + expected.split()))
                if invert:
                    values['clk'] = values['clk'].translate(invert)
                commands.append('v ' + ''.join(values[c] for c in columns))
            out = run('jedsim', ['-e', ';'.join(commands), f'{name}.jed'], work)
            assert 'user expected' not in out and '~X' not in out, (name, out)
            # a wrong expected level is reported
            bad = list(commands)
            bad[-1] = bad[-1].replace('H', 'h').replace('L', 'H').replace('h', 'L')
            out = run('jedsim', ['-e', ';'.join(bad), f'{name}.jed'], work, 1)
            assert 'user expected' in out, (name, out)

        # the ring oscillates while it is enabled
        work = root / 'ring'
        work.mkdir()
        (work / 'ring.pld').write_text(HEADER.format(name='ring') + 'pin 2 = en; pin 23 = r;\nr = !r & en;\n')
        (work / 'ring.si').write_text(HEADER.format(name='ring') + 'ORDER: en, r;\nVECTORS:\n0 L\n1 *\n0 L\n')
        run('cupl', ['-jaxf', 'ring.pld'], work)
        for flags in ('-l', '-fl'):
            out = run('csim', [flags, 'ring'], work, None)
            assert re.search(r'unstable output:\s+r', out), (flags, out)
        out = run('jedsim', ['-e', 'step;set en=1;step;set en=0;step', 'ring.jed'], work)
        steps = re.findall(r'out: r=(\S+)', out)
        assert steps == ['L', '~X', 'L'], out

        # jedsim --project: its vectors pass csim -f on the rebuilt map
        for name, results in (('clock', ('PASS',)), ('hold', ('PASS', 'INCONCLUSIVE'))):
            dest = root / f'{name} project'
            out = run('jedsim', ['-u', library, '--project', dest, '--validate', root / name / f'{name}.jed'],
                      root, None)
            assert out.split(':')[0] in results, (name, out)
            assert (dest / 'recovered.si').exists(), (name, out)
            if out.startswith('INCONCLUSIVE'):
                assert 'passes the test vectors' in out, (name, out)
    print(f'{checks} checks passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
