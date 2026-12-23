#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Logic too large for max7fit's BDD manager fails one try, not the fit.

max7fit maps a design up to four times in each of its passes (variants)
and keeps the BDD functions of every try in one manager, which a later
try may need again. A try whose logic no longer fits in what the tries
before left runs once more with the manager empty, and logic too large
even then fails only that try. Before, the first such try ended the fit
("xc95fit: ...: the logic of ... is too large to work with").

In y = a0 & b0 # .. # a7 & b7 the BDD takes the inputs in the order the
design declares them (all a before all b), in which it has about 2^8
nodes. The twenty outputs z read y as a pad: the first variant collapses
y into each (y & c # ..), which takes many more nodes; the second keeps
the pads (it collapses nodes only where that saves cells) and needs few.
With -bddnodes 10000 the first variant's logic is too large, also in an
empty manager, and the second fits: max7fit writes the POF, reads it back
and compares it with the design, and jedcompare --registers proves it
equivalent to the fit without the limit. With -bddnodes 1000 no variant
fits, and max7fit says why (exit status 1).

Usage: max7fit_bdd_nodes.py <bindir>
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

HEADER = 'Name t; Partno x; Date x; Revision x; Designer x; Company x; Assembly x; Location x;\nDevice epm7128splcc84;\n'
INPUTS = [4, 5, 6, 8, 9, 10, 11, 12, 15, 16, 17, 18, 20, 21, 22, 24]
OUTPUTS = [25, 27, 28, 29, 30, 31, 33, 34, 35, 36, 37, 39, 40, 41, 44, 45, 46, 48, 49, 50]
CONTROLS = [51, 52, 54, 55, 56, 57, 58, 60]


def design():
    lines = [f'pin {p} = a{k};' for k, p in enumerate(INPUTS[:8])]
    lines += [f'pin {p} = b{k};' for k, p in enumerate(INPUTS[8:])]
    lines += [f'pin {p} = c{k};' for k, p in enumerate(CONTROLS)]
    lines.append('pin 61 = y;')
    lines += [f'pin {p} = z{k};' for k, p in enumerate(OUTPUTS)]
    lines.append('y = ' + ' # '.join(f'a{k} & b{k}' for k in range(8)) + ';')
    lines += [f'z{k} = y & c{k % 8} # a{k % 8} & !b{(k + 3) % 8} & c{(k + 1) % 8};' for k in range(len(OUTPUTS))]
    return HEADER + '\n'.join(lines) + '\n'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='max7fit-bdd-') as temp:
        work = Path(temp)

        def run(tool, args, code=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=600)
            out = p.stdout + p.stderr
            assert p.returncode == code, (tool, args, p.returncode, out[-3000:])
            checks += 1
            return out

        (work / 't.pld').write_text(design())
        out = run('cupl', ['-jx', '-u', library, 't.pld'])
        assert 'max7fit: t.pof: EPM7128SLC84' in out, out
        out = run('max7fit', ['t.pla', '-bddnodes', 10000, '-o', 'small.pof'])
        assert 'max7fit: small.pof: EPM7128SLC84' in out and 'xc95fit' not in out, out
        out = run('jedcompare', ['--registers', 't.pof', 'small.pof'])
        assert 'equivalent' in out.lower(), out
        out = run('max7fit', ['t.pla', '-bddnodes', 1000, '-o', 'none.pof'], 1)
        assert 'the design does not fit the EPM7128SLC84: the logic of' in out, out
        assert 'is too large to work with' in out and 'xc95fit' not in out, out
        assert not (work / 'none.pof').exists(), out
        out = run('max7fit', ['t.pla', '-bddnodes', 'x'], 2)
        assert 'takes a count' in out, out
    print(f'PASS: {checks} checks')
    return 0


if __name__ == '__main__':
    sys.exit(main())
