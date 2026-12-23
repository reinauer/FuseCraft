# SPDX-License-Identifier: BSD-2-Clause
"""cupl --new-simulation --from-pld reads a design as the IDE's New
Simulation wizard does.

tests/new_simulation holds designs and the .si template the wizard proposed
for each (8 vectors) before its parser moved to src/shared/newsim.c. The
designs keep the wizard's quirks: quirks.pld (Latin-1, CR LF) has pins
numbered x1 and +7, which the wizard leaves out, a header value cut at ';'
and an unclosed comment; unicode.pld has names of other than ASCII letters.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
exe = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')
cases = Path(__file__).resolve().parent / 'new_simulation'
failures = []


def run(*args, stdin=None):
    return subprocess.run([str(exe), *map(str, args)], input=stdin, capture_output=True,
                          timeout=30)


def expected(path):
    # the files may be checked out with CR LF line ends
    return path.read_bytes().replace(b'\r\n', b'\n')


def check(ok, what, detail=''):
    if not ok:
        failures.append(f'{what}: {detail}')


designs = sorted(cases.glob('*.pld'))
check(len(designs) >= 5, 'designs found', len(designs))
for design in designs:
    name = design.stem
    golden = expected(cases / (name + '.si'))
    result = run('--new-simulation', '--from-pld', design)
    check(result.returncode == 0 and result.stdout == golden, f'{name} .si',
          result.stdout.decode('utf-8', 'replace') + result.stderr.decode())
    result = run('--new-simulation', '--from-pld', '-', '--print', 'si', stdin=design.read_bytes())
    check(result.returncode == 0 and result.stdout == golden, f'{name} from standard input',
          result.stderr)

    # The spec of the signals gives the same template again.
    spec = run('--new-simulation', '--from-pld', design, '--print', 'spec')
    again = run('--new-simulation', '-', stdin=spec.stdout)
    check(spec.returncode == 0 and spec.stdout.startswith(b'name=') and
          f'file={name}\n'.encode() in spec.stdout and again.returncode == 0 and
          again.stdout == golden, f'{name} spec', spec.stderr + again.stderr)
    pinned = cases / (name + '.spec')
    if pinned.exists():
        check(spec.stdout == expected(pinned), f'{name} spec text', spec.stdout)

    # --output-dir writes design.si and never overwrites it.
    with tempfile.TemporaryDirectory(prefix='new-simulation-') as tmp:
        result = run('--new-simulation', '--from-pld', design, '--output-dir', tmp)
        written = Path(tmp) / (name + '.si')
        check(result.returncode == 0 and result.stdout == b'' and written.exists() and
              written.read_bytes() == golden, f'{name} written', result.stderr)
        result = run('--new-simulation', '--from-pld', design, '--output-dir', tmp)
        check(result.returncode == 1 and b'already exists' in result.stderr and
              written.read_bytes() == golden, f'{name} keeps the file', result.stderr)

# Edited rows: the order, roles, active-low marks and the rows left out are
# taken as given; names keep ';' and line breaks through the escapes.
spec = (b'name=Edited\npartno=\ndate=01/02/2027\nvectors=3\n'
        b'signal=1;clk;0;clock;1\n'
        b'signal=2;a\\;b;1;input;1\n'
        b'signal=3;skip;0;input;0\n'
        b'signal=;line\\nbreak\\\\x;0;;\n'
        b'signal=23;y;1;output\n')
result = run('--new-simulation', '-', stdin=spec)
check(result.returncode == 0 and result.stdout.startswith(
    b'Name     Edited;\nPartNo   ;\nDate     01/02/2027;\nRevision 01;\nDesigner Engineer;\n'
    b'Company  FuseCraft;\nAssembly None;\nLocation None;\nDevice   g16v8a;\n') and
    b'ORDER: clk, !a;b, line\nbreak\\x, %2, !y;\n\nVECTORS:\nC00  *\nC01  *\nC10  *\n'
    in result.stdout, 'signal lines', result.stdout + result.stderr)
result = run('--new-simulation', '-', '--print', 'spec', stdin=spec)
check(result.returncode == 0 and result.stdout == (
    b'name=Edited\npartno=\ndate=01/02/2027\nrevision=01\ndesigner=Engineer\ncompany=FuseCraft\n'
    b'assembly=None\nlocation=None\ndevice=g16v8a\nvectors=3\n'
    b'signal=1;clk;0;clock;1\nsignal=2;a\\;b;1;input;1\nsignal=3;skip;0;input;0\n'
    b'signal=;line\\nbreak\\\\x;0;input;1\nsignal=23;y;1;output;1\n'),
    'signal lines printed', result.stdout + result.stderr)

# Mistakes are reported with their line.
for text, message in ((b'signal=1;a;0;bogus;1\n', b'role'),
                      (b'signal=1;a;x;input;1\n', b'active low'),
                      (b'signal=1;a;0;input;2\n', b'include'),
                      (b'signal=1;a;0;input;1;extra\n', b'pin;name'),
                      (b'signal=1;a;0;input;1\ninput=2;b;0\n', b'either')):
    result = run('--new-simulation', '-', stdin=text)
    check(result.returncode == 1 and result.stdout == b'' and message in result.stderr,
          f'spec error {text!r}', result.stderr)
result = run('--new-design', '-', stdin=b'signal=1;a;0;input;1\n')
check(result.returncode == 1 and b'--new-simulation' in result.stderr, 'signal in --new-design',
      result.stderr)
for args in (('--new-design', '--from-pld', designs[0]),
             ('--new-simulation', '-', '--from-pld', designs[0]),
             ('--new-simulation', '--from-pld', designs[0], '--print', 'source')):
    result = run(*args, stdin=b'')
    check(result.returncode == 1 and b'USAGE' in result.stderr, f'usage {args}', result.stderr)
result = run('--new-simulation', '--from-pld', cases / 'missing.pld')
check(result.returncode == 1 and b'cannot read' in result.stderr, 'missing design', result.stderr)
result = run('--help')
check(result.returncode == 0 and b'--from-pld' in result.stdout, '--help lists --from-pld')

if failures:
    print('\n'.join(failures))
    sys.exit(1)
print(f'{len(designs)} designs checked')
