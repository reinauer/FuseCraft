#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Build the Icarus preprocessor, compiler and simulator as ES modules."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess

from icarus_source import COMMIT, fetch_source, bundle_sources

ROOT = Path(__file__).resolve().parent.parent


def run(args, cwd, env):
    print('+', ' '.join(map(str, args)), flush=True)
    subprocess.run(list(map(str, args)), cwd=cwd, env=env, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--emscripten', type=Path, required=True)
    parser.add_argument('--jobs', type=int, default=4)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    work, output = args.work.resolve(), args.output.resolve()
    work.mkdir(parents=True, exist_ok=True)
    output.mkdir(parents=True, exist_ok=True)
    source = fetch_source(work / 'upstream')
    patch = ROOT / 'packaging/icarus/wasm.patch'
    env = dict(os.environ)
    env['PATH'] = str(args.emscripten.resolve()) + os.pathsep + env['PATH']
    env.update(CC='emcc', CXX='em++', AR='emar', RANLIB='emranlib',
               CC_FOR_BUILD='cc', CFLAGS='-O2', CXXFLAGS='-O2 -fexceptions',
               LC_ALL='C', ac_cv_lib_readline_readline='no',
               ac_cv_lib_readline_add_history='no', ac_cv_lib_history_add_history='no',
               ac_cv_lib_termcap_tputs='no', ac_cv_lib_z_gzwrite='no',
               ac_cv_lib_bz2_main='no', ac_cv_lib_bz2_BZ2_bzdopen='no',
               ac_cv_header_readline_readline_h='no',
               ac_cv_header_readline_history_h='no')
    identity = {
        'source': COMMIT,
        'patch': hashlib.sha256(patch.read_bytes()).hexdigest(),
        'recipe': hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
        'sdk': str(args.emscripten.resolve()),
        'version': subprocess.check_output(['emcc', '--version'], env=env, text=True),
        'host_compiler': subprocess.check_output(['cc', '--version'], env=env, text=True),
    }
    signature = hashlib.sha256(json.dumps(identity, sort_keys=True).encode()).hexdigest()[:20]
    # A source, recipe or SDK change gets a separate build tree. Never pair
    # cached objects from one configuration with another source archive.
    configuration = work / signature
    configuration.mkdir(exist_ok=True)
    (configuration / 'inputs.json').write_text(json.dumps(identity, indent=2) + '\n')
    patched = configuration / 'source'
    if not patched.exists():
        shutil.copytree(source, patched)
        run(['patch', '-p1', '-i', patch], patched, env)
    if not (patched / 'configure').exists():
        run(['sh', 'autoconf.sh'], patched, env)
    build = configuration / 'build'
    build.mkdir(exist_ok=True)
    if not (build / 'Makefile').exists():
        run([patched / 'configure', '--host=wasm32-unknown-emscripten',
             '--prefix=/icarus', '--disable-libveriuser'], build, env)

    # Compile the existing object lists. Linking the sole backend and built-in
    # VPI tables statically removes shared-library loading from the browser.
    objects = {}
    specs = {'compiler': ('', '$(O)'), 'backend': ('tgt-vvp', '$(O)'),
             'preprocessor': ('ivlpp', '$(O)'), 'simulator': ('vvp', 'main.o $(O)'),
             'vpi': ('vpi', '$(O) $(OPP) $(V2005) $(VA_MATH) $(V2009)')}
    for name, (directory, variables) in specs.items():
        folder = build / directory
        (folder / 'dep').mkdir(exist_ok=True)
        helper = folder / 'fusecraft-wasm.mk'
        text = f'fusecraft-objects: {variables}\n\t@printf "%s\\n" $(sort {variables}) > fusecraft-objects.txt\n'
        if name == 'vpi':
            for obj, symbol in [('sys_table.o', 'system'), ('v2005_math.o', 'v2005'),
                                ('v2009_table.o', 'v2009'), ('va_math.o', 'va')]:
                text += f'{obj}: CPPFLAGS += -Dvlog_startup_routines=fusecraft_{symbol}_startup\n'
        helper.write_text(text)
        run(['make', '-f', 'Makefile', '-f', helper.name, f'-j{args.jobs}',
             'fusecraft-objects'], folder, env)
        objects[name] = [folder / obj for obj in (folder / 'fusecraft-objects.txt').read_text().split()]

    flags = ['-O2', '-fexceptions', '-sMODULARIZE=1', '-sEXPORT_ES6=1',
             '-sENVIRONMENT=web,worker,node', '-sINVOKE_RUN=0', '-sEXIT_RUNTIME=1',
             '-sALLOW_MEMORY_GROWTH=1', '-sSTACK_SIZE=8388608',
             '-sFORCE_FILESYSTEM=1', '-sEXPORTED_RUNTIME_METHODS=FS,ENV,callMain',
             '-sDYNAMIC_EXECUTION=0']
    for name, parts in [('ivlpp', ['preprocessor']), ('ivl', ['compiler', 'backend']),
                        ('vvp', ['simulator', 'vpi'])]:
        inputs = [str(obj) for part in parts for obj in objects[part]]
        run(['em++', *flags, *inputs, '-o', output / f'icarus-{name}.mjs'], build, env)
    shutil.copyfile(patched / 'tgt-vvp/vvp.conf.in', output / 'icarus-vvp.conf')
    bundle_sources(source, output, [Path(__file__), ROOT / 'tools/icarus_source.py'], [patch])


if __name__ == '__main__':
    main()
