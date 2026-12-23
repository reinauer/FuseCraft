# SPDX-License-Identifier: BSD-2-Clause
"""cupl --new-design and --new-simulation write the IDE's New Project and
New Simulation files.

tests/new_design holds specs and the files the IDE's dialogs wrote for them
(name.source, name.pins, name.module, name.unnumbered, name.si); the
command line must give the same bytes.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
exe = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')
library = bindir.parent / 'share/fusecraft/fusecraft.dl'
cases = Path(__file__).resolve().parent / 'new_design'
env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
env.pop('LIBCUPL', None)
failures = []


def run(*args, stdin=None, cwd=None):
    return subprocess.run([str(exe), *map(str, args)], input=stdin, cwd=cwd, env=env,
                          capture_output=True, timeout=30)


def expected(path):
    # the files may be checked out with CR LF line ends
    return path.read_bytes().replace(b'\r\n', b'\n')


def check(ok, what, detail=''):
    if not ok:
        failures.append(f'{what}: {detail}')


def spec_with_file(spec, stem, tmp):
    copy = Path(tmp) / (spec.stem + '.spec')
    copy.write_bytes(spec.read_bytes().replace(b'\r\n', b'\n') + f'file={stem}\n'.encode())
    return copy


specs = sorted(cases.glob('*.spec'))
check(len(specs) >= 15, 'specs found', len(specs))
for spec in specs:
    name = spec.stem
    si = cases / (name + '.si')
    if si.exists():
        result = run('--new-simulation', spec, '-u', library)
        check(result.returncode == 0 and result.stdout == expected(si), f'{name} .si',
              result.stdout.decode('utf-8', 'replace') + result.stderr.decode())
        with tempfile.TemporaryDirectory(prefix='new-design-') as tmp:
            result = run('--new-simulation', spec_with_file(spec, 'sim', tmp), '--output-dir', tmp)
            written = Path(tmp) / 'sim.si'
            check(result.returncode == 0 and result.stdout == b'' and written.exists() and
                  written.read_bytes() == expected(si), f'{name} .si written', result.stderr)
        continue

    for what in ('source', 'pins', 'module', 'unnumbered'):
        golden = cases / f'{name}.{what}'
        result = run('--new-design', spec, '-u', library, '--print', what)
        if golden.exists():
            check(result.returncode == 0 and result.stdout == expected(golden), f'{name} {what}',
                  result.stdout.decode('utf-8', 'replace') + result.stderr.decode())
        elif what == 'pins':
            check(result.returncode != 0 and result.stdout == b'', f'{name} has no pins')
        elif what == 'unnumbered':
            check(result.returncode == 0 and result.stdout == b'', f'{name} unnumbered',
                  result.stdout)

    # The resolved spec gives the same source without the library.
    result = run('--new-design', spec, '-u', library, '--print', 'spec')
    again = run('--new-design', '-', '--print', 'source', stdin=result.stdout)
    check(result.returncode == 0 and b'*;' not in result.stdout and again.returncode == 0 and
          again.stdout == expected(cases / f'{name}.source'), f'{name} resolved spec',
          again.stderr)

    # --output-dir writes what the dialog's OK writes, or refuses as it does.
    with tempfile.TemporaryDirectory(prefix='new-design-') as tmp:
        copy = spec_with_file(spec, 'design', tmp)
        out = Path(tmp) / 'out'
        out.mkdir()
        result = run('--new-design', copy, '-u', library, '--output-dir', out)
        unnumbered = cases / f'{name}.unnumbered'
        if unnumbered.exists():
            check(result.returncode == 1 and b'need a package pin number' in result.stderr and
                  not list(out.iterdir()), f'{name} refuses unnumbered pins', result.stderr)
            continue
        files = sorted(p.name for p in out.iterdir())
        source = [p for p in out.iterdir() if p.suffix != '.pins']
        check(result.returncode == 0 and result.stdout == b'' and len(source) == 1 and
              source[0].stem == 'design' and source[0].read_bytes() == expected(cases / f'{name}.source'),
              f'{name} source written', f'{files} {result.stderr}')
        pins = cases / f'{name}.pins'
        if pins.exists():
            written = out / 'design.pins'
            check(written.exists() and written.read_bytes() == expected(pins), f'{name} pins written',
                  files)
        else:
            check(not (out / 'design.pins').exists(), f'{name} writes no pins')
        result = run('--new-design', copy, '-u', library, '--output-dir', out)
        check(result.returncode == 1 and b'already exists' in result.stderr and
              sorted(p.name for p in out.iterdir()) == files, f'{name} keeps existing files',
              result.stderr)

# The default library is found as for compiling (here through FUSECRAFT_SHARE).
result = run('--new-design', cases / 'gal16v8_cupl.spec')
check(result.returncode == 0 and result.stdout == expected(cases / 'gal16v8_cupl.source'),
      'default library', result.stderr)

# Empty and missing fields take the dialog's defaults.
result = run('--new-design', '-', '--print', 'spec', stdin=b'name=\ndate=01/01/2027\n')
check(result.returncode == 0 and result.stdout == (
    b'name=NewDesign\npartno=00\ndate=01/01/2027\nrevision=01\ndesigner=Engineer\n'
    b'company=FuseCraft\nassembly=None\nlocation=None\ndevice=g16v8a\nlanguage=cupl\n'),
    'defaults', result.stdout + result.stderr)

# Mistakes in a spec are reported with their line and write nothing.
for text, message in ((b'nmae=x\n', b'unknown key'),
                      (b'language=c\n', b'unknown language'),
                      (b'input=1;a;yes\n', b'active low'),
                      (b'pinnode=*;n;0\n', b'no default number'),
                      (b'clock=1;c;0\n', b'--new-simulation'),
                      (b'just text\n', b'key=value')):
    result = run('--new-design', '-', stdin=text)
    check(result.returncode == 1 and result.stdout == b'' and message in result.stderr and
          b'-:1:' in result.stderr, f'spec error {text!r}', result.stderr)
result = run('--new-design', cases / 'gal16v8_cupl.spec', '--print', 'nothing')
check(result.returncode == 1 and result.stdout == b'', 'unknown --print')
result = run('--new-design', cases / 'gal16v8_cupl.spec', '--bogus')
check(result.returncode == 1 and b'USAGE' in result.stderr, 'unknown option')
result = run('--help')
check(result.returncode == 0 and b'--new-design spec' in result.stdout and
      b'--new-simulation spec' in result.stdout, '--help lists --new-design')

if failures:
    print('\n'.join(failures))
    sys.exit(1)
print(f'{len(specs)} specs checked')
