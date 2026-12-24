# SPDX-License-Identifier: BSD-2-Clause
"""The tools look for fusecraft.dl only: neither lincupl.dl, the library's
name in LinCUPL, nor the share/lincupl directories of LinCUPL 2.x are used."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

bindir = Path(sys.argv[1]).resolve()
suffix = '.exe' if os.name == 'nt' else ''
library = bindir.parent / 'share/fusecraft/fusecraft.dl'
base = {k: v for k, v in os.environ.items() if k not in ('LIBCUPL', 'FUSECRAFT_SHARE')}


def cbld(program, cwd, **extra):
    """The output of cbld -t, which names the library it read"""
    result = subprocess.run([str(program), '-t'], cwd=cwd, env=dict(base, **extra),
                            capture_output=True, text=True, timeout=30,
                            stdin=subprocess.DEVNULL)
    return (result.stdout + result.stderr).replace('\\', '/')


def uses(output, library):
    """cbld read `library` (a path ending) and listed its devices"""
    return library in output and 'g16v8' in output.lower()


def unused(output):
    """cbld found no library, so in particular no lincupl.dl"""
    return 'lincupl.dl' not in output.lower() and 'g16v8' not in output.lower()


with tempfile.TemporaryDirectory(prefix='library-search-') as tmp:
    root = Path(tmp)
    old = root / 'old'
    old.mkdir()
    shutil.copyfile(library, old / 'lincupl.dl')
    new = root / 'new'
    new.mkdir()
    shutil.copyfile(library, new / 'fusecraft.dl')
    wincupl = root / 'wincupl'
    wincupl.mkdir()
    shutil.copyfile(library, wincupl / 'Atmel.dl')
    tool = bindir / ('cbld' + suffix)

    # A directory named by LIBCUPL may hold fusecraft.dl, or WinCUPL's
    # Atmel.dl or cupl.dl, but not lincupl.dl.
    output = cbld(tool, root, LIBCUPL=str(new))
    assert uses(output, 'new/fusecraft.dl'), output
    output = cbld(tool, root, LIBCUPL=str(wincupl))
    assert uses(output, 'wincupl/Atmel.dl'), output
    output = cbld(tool, root, LIBCUPL=str(old))
    assert unused(output), 'lincupl.dl was used: ' + output

    # Without LIBCUPL: a program whose FUSECRAFT_SHARE, share directory and
    # working directory hold lincupl.dl in share/lincupl finds no library.
    # (The copied program needs no libraries of the build; on Windows it
    # might, so this part runs elsewhere.)
    installed = [Path('/usr/local/share/fusecraft/fusecraft.dl'), Path('/usr/share/fusecraft/fusecraft.dl')]
    if os.name != 'nt' and not any(p.exists() for p in installed):
        prefix = root / 'prefix'
        (prefix / 'bin').mkdir(parents=True)
        shutil.copy2(tool, prefix / 'bin' / tool.name)
        for share in (prefix / 'share/lincupl', prefix / 'bin/share/lincupl', prefix / 'share/fusecraft'):
            share.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(library, prefix / 'share/lincupl/lincupl.dl')
        shutil.copyfile(library, prefix / 'bin/share/lincupl/lincupl.dl')
        shutil.copyfile(library, prefix / 'share/fusecraft/lincupl.dl')
        work = root / 'work'
        (work / 'share/lincupl').mkdir(parents=True)
        shutil.copyfile(library, work / 'share/lincupl/lincupl.dl')
        shutil.copyfile(library, work / 'lincupl.dl')
        copy = prefix / 'bin' / tool.name
        for share in (prefix / 'share/lincupl', prefix / 'share/fusecraft'):
            output = cbld(copy, work, FUSECRAFT_SHARE=str(share))
            assert unused(output), f'lincupl.dl was used ({share}): ' + output
        output = cbld(copy, work)
        assert unused(output), 'lincupl.dl was used: ' + output
        # the same layout with fusecraft.dl is found
        shutil.copyfile(library, prefix / 'share/fusecraft/fusecraft.dl')
        output = cbld(copy, work)
        assert uses(output, 'share/fusecraft/fusecraft.dl'), output

print('PASS: the library search ignores lincupl.dl and share/lincupl')
