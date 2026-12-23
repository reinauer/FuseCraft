#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Build the pinned GHDL VHDL synthesizer for an isolated browser worker."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tarfile

from ghdl_source import (ROOT, VERSION, COMMIT, fetch_source, download, extract, apply_port_adapter,
                         apply_names_patch, bundle_sources)

ADAWP_VERSION = '24.0.0'
ADAWP_URL = 'https://github.com/godunko/adawebpack/releases/download/24.0.0/adawebpack-24.0.0.tar.gz'
ADAWP_SHA256 = '8edaae8b9987a20aec430d750f30033f12f953ce2b6437afb87fbf8cc1063796'
GCC_URL = 'https://ftp.gnu.org/gnu/gcc/gcc-14.2.0/gcc-14.2.0.tar.xz'
GCC_SHA256 = 'a7b39bc69cbf9e25826c5a60ab26477001f7c08d85cec04bc0e29cabed6f3cc9'
GCC_UNITS = '''gnat a-chahan a-chlat1 a-strmap a-stmaco a-strsea a-strunb__shared
s-bitops s-bytswa s-imglli s-vs_lli s-vallli s-valllli s-vallllu s-valllf
g-sechas g-sehash g-sha1 g-bytswa g-hesora i-c i-cstrea s-crtl'''.split()
IMAGE = 'fusecraft-ghdl-wasm:6.1.0'
ADAPTERS = ROOT / 'packaging/ghdl/wasm'


def run(*args, **kwargs):
    command = list(map(str, args))
    print('+', ' '.join(command[:8]), '...' if len(command) > 8 else '', flush=True)
    return subprocess.run(command, check=True, **kwargs)


def write(path, data):
    path = Path(path)
    data = data.encode() if isinstance(data, str) else data
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.is_file() and path.read_bytes() == data:
        return
    if path.exists():
        path.chmod(0o644)
    path.write_bytes(data)


def replace_checked(text, before, after):
    if before not in text:
        raise RuntimeError('The pinned GHDL runtime adaptation no longer applies')
    return text.replace(before, after)


def ghdl_text(name, text):
    if name == 'fusecraft_ghdl.adb':
        text = replace_checked(text, 'with Ghdlprint;\n', '')
        text = replace_checked(text, '   Ghdlprint.Register_Commands;\n', '')
        text = 'with System.Init;\nwith System.Standard_Library;\n' + text
    elif name == 'ghdlmain.adb':
        # The bareboard runtime preserves local handlers. A propagated fatal
        # diagnostic ends this fresh module; it has no exception occurrence
        # object that a top-level bug-report formatter can inspect.
        text = replace_checked(text, 'when E: others =>\n         Bug.Disp_Bug_Box (E);',
                               'when others =>\n         Simple_IO.Put_Line_Err ("GHDL compilation failed");')
    elif name == 'ghdlcomp.adb':
        # This simulation command is not registered by our driver. Naming
        # the same exception avoids unsupported occurrence re-raising.
        text = replace_checked(text, '               raise;',
                               '               raise Compilation_Error;')
    elif name == 'synthesis.adb':
        text = replace_checked(text, 'with Synth.Verilog_Insts;\n', '')
        text = replace_checked(text, '      Synth.Verilog_Insts.Synth_All_Instances;\n', '')
    return text


def runtime_text(name, text):
    if name == 'a-strunb.adb':
        # These Translate overloads are unused by GHDL. Their exceptional
        # cleanup cannot run after a fatal module exit; normal refcounting
        # and deallocation remain the complete upstream implementation.
        text = replace_checked(text, '''   exception
      when others =>
         Unreference (DR);

         raise;
   end Translate;''', '   end Translate;')
        text = replace_checked(text, '''   exception
      when others =>
         if DR /= null then
            Unreference (DR);
         end if;

         raise;
   end Translate;''', '   end Translate;')
    elif name == 's-bytswa.ads':
        # GHDL's SHA1 uses the 16/32/64-bit routines. The compiler does not
        # expose an unused 128-bit scalar intrinsic on wasm32.
        text = '\n'.join(line for line in text.split('\n') if not any(
            value in line for value in ('subtype U128', 'function Bswap_128', '__builtin_bswap128')))
    return text


def prepare(work):
    source, archive = fetch_source(work)
    apply_port_adapter(source)
    apply_names_patch(source)
    tool_archive = download(ADAWP_URL, work / 'download/adawebpack-24.0.0.tar.gz', ADAWP_SHA256)
    toolchain = work / 'toolchain/adawebpack'
    if not (toolchain / 'bin/llvm-gcc').is_file():
        extract(tool_archive, work / 'toolchain')
    gcc_archive = download(GCC_URL, work / 'download/gcc-14.2.0.tar.xz', GCC_SHA256)
    inc = work / 'runtime/adainclude'
    for path in (toolchain / 'lib/rts-native').rglob('*'):
        if path.is_file():
            write(work / 'runtime' / path.relative_to(toolchain / 'lib/rts-native'), path.read_bytes())
    wanted = {unit + suffix for unit in GCC_UNITS for suffix in ('.ads', '.adb')}
    with tarfile.open(gcc_archive, mode='r|xz') as package:
        for member in package:
            parent, _, name = member.name.rpartition('/')
            if parent == 'gcc-14.2.0/gcc/ada/libgnat' and name in wanted:
                with package.extractfile(member) as data:
                    target = name.replace('__shared', '')
                    write(inc / target, runtime_text(target, data.read().decode()))
    flattened = work / 'source'
    for directory in ('src', 'src/vhdl', 'src/verilog', 'src/synth', 'src/psl',
                      'src/grt', 'src/ghdldrv', 'src/vhdl/translate'):
        for path in (source / directory).glob('*.ad?'):
            write(flattened / path.name, ghdl_text(path.name, path.read_text()))
    for path in ADAPTERS.glob('*.ad?'):
        write((inc if path.name[1:2] == '-' else flattened) / path.name, path.read_bytes())
    run('patch', '-p1', '-i', ADAPTERS / 'secondary-stack.patch', cwd=inc)
    # Apply the reviewed stdio ABI patch to a disposable source layout.
    patch_root = work / 'stdio-patch'
    write(patch_root / 'src/grt/grt-stdio.ads', (source / 'src/grt/grt-stdio.ads').read_bytes())
    run('patch', '-p1', '-i', ADAPTERS / 'stdio.patch', cwd=patch_root)
    write(flattened / 'grt-stdio.ads', (patch_root / 'src/grt/grt-stdio.ads').read_bytes())
    paths = (source / 'default_paths.ads.in').read_text()
    substitutions = {'INSTALL_PREFIX': '/opt/ghdl', 'LIBDIR_SUFFIX': 'lib',
                     'LIBGHDLDIR_SUFFIX': 'lib/ghdl', 'INCDIR_SUFFIX': 'include',
                     'COMPILER_GCC': '', 'COMPILER_MCODE': '', 'COMPILER_LLVM': '',
                     'COMPILER_DEBUG': '', 'POST_PROCESSOR': '', 'SOEXT': '.wasm',
                     'EXEEXT': '', 'default_pic': 'false', 'backend_version': 'WebAssembly'}
    for name, value in substitutions.items():
        paths = paths.replace('@' + name + '@', value)
    if re.search(r'@[A-Za-z_]+@', paths):
        raise RuntimeError('Unexpanded GHDL browser installation paths')
    write(flattened / 'default_paths.ads', paths)
    version = (source / 'src/version.in').read_text()
    for name, value in {'VER': VERSION, 'REF': 'v' + VERSION, 'HASH': COMMIT,
                        'DESC': 'FuseCraft browser synthesis'}.items():
        version = version.replace('@' + name + '@', value)
    write(flattened / 'version.ads', version)
    write(flattened / 'ghdlsynth_maybe.ads', 'with Ghdlsynth;\npackage Ghdlsynth_Maybe renames Ghdlsynth;\n')
    write(flattened / 'grt-readline.ads', 'with Grt.Readline_None;\npackage Grt.Readline renames Grt.Readline_None;\n')
    for name in ('gcc', 'gnat', 'gnatbind', 'gnatlink', 'gnatls', 'gnatmake',
                 'gnatchop', 'gnatname', 'gnatprep', 'gnatclean', 'gnatkr'):
        wrapper = toolchain / 'bin' / f'llvm-{name}-14'
        write(wrapper, f'#!/bin/sh\nexec "$(dirname "$0")/llvm-{name}" "$@"\n')
        wrapper.chmod(0o755)
    write(work / 'ghdl.gpr', f'''project Ghdl is
 for Target use "llvm";
 for Runtime ("Ada") use "{work / 'runtime'}";
 for Source_Dirs use ("source", "runtime/adainclude");
 for Object_Dir use "objects";
 for Main use ("fusecraft_ghdl.adb");
 package Compiler is
  for Default_Switches ("Ada") use
   ("--target=wasm32", "-O1", "-gnat12", "-gnatg", "-gnatyN", "-gnatws");
 end Compiler;
end Ghdl;
''')
    return source, archive, toolchain


def compile_and_link(work, output, source, toolchain, libraries, jobs):
    env = os.environ.copy()
    env['PATH'] = str(toolchain / 'bin') + os.pathsep + env.get('PATH', '')
    objects = work / 'objects'
    objects.mkdir(exist_ok=True)
    run('gprbuild', '-c', '-p', '-P', work / 'ghdl.gpr', f'-j{jobs}', env=env)
    bind = run('llvm-gnatbind', '-n', '-Lghdlwasm_', '--RTS=' + str(work / 'runtime'),
               '-aO' + str(objects), '-aI' + str(work / 'runtime/adainclude'),
               '-aI' + str(work / 'source'), '-o', 'b_ghdlwasm.adb', '-O',
               'fusecraft_ghdl.ali', cwd=objects, env=env, capture_output=True, text=True)
    linked = [line.strip() for line in bind.stdout.splitlines() if line.strip().endswith('.o')]
    if not linked:
        raise RuntimeError('GNAT binder did not supply the synthesis object list')
    run('llvm-gcc', '-c', '--target=wasm32', '-O1', '-gnatg', '-gnatyN', '-gnatws',
        '--RTS=' + str(work / 'runtime'), '-I' + str(work / 'runtime/adainclude'),
        '-I' + str(objects), 'b_ghdlwasm.adb', cwd=objects, env=env)
    output.mkdir(parents=True, exist_ok=True)
    run('emcc', '-O1', *linked, 'b_ghdlwasm.o', *sorted(ADAPTERS.glob('*.c')),
        source / 'src/grt/grt-cstdio.c', source / 'src/grt/grt-cdynload.c',
        '-Wl,--fatal-warnings', '-Wl,--error-limit=0', '-sMODULARIZE=1',
        '-sEXPORT_ES6=1', '-sEXPORT_NAME=createGhdl', '-sENVIRONMENT=web,worker,node',
        '-sALLOW_MEMORY_GROWTH=1', '-sINITIAL_MEMORY=67108864',
        '-sMAXIMUM_MEMORY=2147483648', '-sTOTAL_STACK=16777216',
        '-sEXIT_RUNTIME=1', '-sINVOKE_RUN=0', '-sNODEJS_CATCH_EXIT=0',
        '-sNODEJS_CATCH_REJECTION=0',
        '-sEXPORTED_FUNCTIONS=["_fusecraft_ghdl_run","_malloc","_free"]',
        '-sEXPORTED_RUNTIME_METHODS=["FS"]', '-sFORCE_FILESYSTEM=1',
        '--preload-file', str(libraries) + '@/opt/ghdl/lib/ghdl',
        '-o', output / 'ghdl-core.js', cwd=objects, env=env)
    # Emscripten 3.1.6's ESM loader still uses these CommonJS helpers in Node.
    # This conditional stays inert in a real browser worker.
    core = output / 'ghdl-core.js'
    preamble = '''let require, __dirname;
if (typeof process === 'object' && process.versions?.node) {
  require = (await import('node:module')).createRequire(import.meta.url);
  __dirname = (await import('node:url')).fileURLToPath(new URL('.', import.meta.url));
}
'''
    write(core, preamble + core.read_text())
    write(output / 'ghdl.js', (ADAPTERS / 'ghdl.js').read_bytes())
    write(output / 'package.json', '{"type":"module"}\n')


def library_prefix(work, requested, jobs):
    prefix = requested or ROOT / 'build/ghdl-native/install'
    metadata = prefix / 'fusecraft-ghdl.json'
    if not metadata.is_file() or json.loads(metadata.read_text()).get('commit') != COMMIT:
        prefix = work / 'native'
        run(sys.executable, ROOT / 'tools/build_ghdl_native.py', '--work', work / 'native-build',
            '--prefix', prefix, '--jobs', jobs)
    libraries = prefix / 'lib/ghdl'
    for name in ('std/v93/std-obj93.cf', 'std/v08/std-obj08.cf',
                 'ieee/v93/ieee-obj93.cf', 'ieee/v08/ieee-obj08.cf'):
        if not (libraries / name).is_file():
            raise RuntimeError(f'GHDL browser standard library is missing {name}')
    return prefix


def emscripten_notices():
    root = Path(shutil.which('emcc')).resolve().parent
    distribution_notices = Path('/usr/share/doc/emscripten/copyright')
    license_file = root / 'LICENSE'
    if not license_file.is_file():
        license_file = distribution_notices
    if not license_file.is_file():
        raise RuntimeError('Cannot find the Emscripten runtime license notices')
    notices = [('Emscripten-LICENSE.txt', license_file)]
    for name, relative in (
        ('musl-COPYRIGHT.txt', 'system/lib/libc/musl/COPYRIGHT'),
        ('compiler-rt-LICENSE.txt', 'system/lib/compiler-rt/LICENSE.TXT'),
    ):
        path = root / relative
        if not path.is_file():
            # Debian consolidates compiler-rt's notices and LLVM exceptions
            # in its copyright file and supplies Apache's text separately.
            if name == 'compiler-rt-LICENSE.txt' and distribution_notices.is_file() and \
                    'system/lib/compiler-rt/*' in distribution_notices.read_text():
                if license_file != distribution_notices:
                    notices.append(('compiler-rt-NOTICES.txt', distribution_notices))
                apache = Path('/usr/share/common-licenses/Apache-2.0')
                if not apache.is_file():
                    raise RuntimeError('Cannot find the compiler-rt Apache license text')
                notices.append(('Apache-2.0.txt', apache))
                continue
            raise RuntimeError(f'Cannot find the Emscripten runtime notice: {relative}')
        notices.append((name, path))
    return notices


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work', type=Path, default=ROOT / 'build/ghdl-wasm')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--jobs', type=int, default=4)
    parser.add_argument('--native-prefix', type=Path)
    parser.add_argument('--docker', action='store_true')
    parser.add_argument('--inside-container', action='store_true', help=argparse.SUPPRESS)
    args = parser.parse_args()
    work, output = args.work.resolve(), args.output.resolve()
    work.mkdir(parents=True, exist_ok=True)
    output.mkdir(parents=True, exist_ok=True)
    if not args.inside_container and (args.docker or platform.system() != 'Linux'):
        # A Docker build does not need an Ada compiler on its host. Reuse
        # matching prebuilt catalogs when present; otherwise the container
        # builds them with its own pinned prerequisites.
        prefix = (args.native_prefix or ROOT / 'build/ghdl-native/install').resolve()
        metadata = prefix / 'fusecraft-ghdl.json'
        reuse = metadata.is_file() and json.loads(metadata.read_text()).get('commit') == COMMIT
        run('docker', 'build', '--platform', 'linux/amd64', '-t', IMAGE,
            '-f', ROOT / 'packaging/ghdl/wasm.Dockerfile', ROOT / 'packaging/ghdl')
        mounts = ['-v', str(prefix) + ':/native:ro'] if reuse else []
        native = ['--native-prefix', '/native'] if reuse else []
        run('docker', 'run', '--rm', '--platform', 'linux/amd64',
            '-v', str(ROOT) + ':/repo:ro', '-v', str(work) + ':/work',
            '-v', str(output) + ':/output', *mounts,
            '-w', '/repo', IMAGE, 'python3', '/repo/tools/build_ghdl_wasm.py',
            '--inside-container', '--work', '/work', '--output', '/output',
            *native, '--jobs', args.jobs)
        return
    source, archive, toolchain = prepare(work)
    prefix = library_prefix(work, args.native_prefix, args.jobs)
    compile_and_link(work, output, source, toolchain, prefix / 'lib/ghdl', args.jobs)
    changes = ['packaging/ghdl/ports.patch', 'packaging/ghdl/names.patch',
               'packaging/ghdl/fusecraft_ports.ads',
               'packaging/ghdl/fusecraft_ports.adb', 'packaging/ghdl/fusecraft_analysis.ads',
               'packaging/ghdl/fusecraft_analysis.adb', 'packaging/ghdl/fusecraft_ghdl.adb',
               'packaging/ghdl/wasm/', 'tools/build_ghdl_wasm.py']
    bundle_sources(source, archive, output / 'sources', changes, work / 'runtime/adainclude',
                   emscripten_notices())
    write(output / 'LICENSES.txt', (output / 'sources/LICENSES.txt').read_bytes())
    manifest = {'name': 'GHDL', 'version': VERSION, 'commit': COMMIT,
                'adawebpack': {'version': ADAWP_VERSION, 'url': ADAWP_URL, 'sha256': ADAWP_SHA256},
                'gcc_runtime': {'version': '14.2.0', 'url': GCC_URL, 'sha256': GCC_SHA256},
                'source': f'sources/ghdl-{VERSION}-sources.tar.gz',
                'assets': {p.relative_to(output).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                           for p in sorted(output.rglob('*')) if p.is_file() and p.name != 'manifest.json'}}
    write(output / 'manifest.json', json.dumps(manifest, indent=2) + '\n')
    print(f'Built GHDL {VERSION} WebAssembly runtime: {output}')


if __name__ == '__main__':
    main()
