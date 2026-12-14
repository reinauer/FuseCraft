#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Build a relocatable GHDL analysis and synthesis runtime."""
import argparse
from itertools import chain
import json
import os
from pathlib import Path
import platform
import re
import shutil
import stat
import subprocess
import tempfile

from ghdl_source import ROOT, VERSION, COMMIT, fetch_source, bundle_sources, download, extract, apply_port_adapter

GNAT_VERSION = '14.2.0-1'
GNAT_ARCHIVES = {
    'arm64': ('aarch64', 'cc5517d65c2074807c8ae97b671e852ed70e307a457e7acde0a848a9394e31c5'),
    'x86_64': ('x86_64', 'bfef513a8f7f665563c1e64046083e52dfd90aa63665bb2248fac293d0ef841e'),
}


def run(*args, **kwargs):
    print('+', ' '.join(map(str, args)), flush=True)
    return subprocess.run(list(map(str, args)), check=True, **kwargs)


def macos_gnat(work, architecture):
    machine, checksum = GNAT_ARCHIVES[architecture]
    name = f'gnat-{machine}-darwin-{GNAT_VERSION}'
    archive = download(f'https://github.com/alire-project/GNAT-FSF-builds/releases/download/gnat-{GNAT_VERSION}/{name}.tar.gz',
                       work / 'download' / f'gnat-{machine}.tar.gz', checksum)
    prefix = work / 'toolchains' / name
    if not prefix.exists():
        extract(archive, work / 'toolchains')
    return prefix


def build_one(source, directory, prefix, jobs, architecture, deployment,
              windows_libraries=None):
    directory.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    if prefix:
        env['PATH'] = str(prefix / 'bin') + os.pathsep + env.get('PATH', '')
    cross = 'x86_64-w64-mingw32-' if windows_libraries else ''
    gnat = shutil.which(cross + 'gnatmake', path=env['PATH'])
    if not gnat:
        raise RuntimeError(f'GHDL requires {cross}gnatmake; install the Ada compiler first')
    env.update(GNATMAKE=gnat, CC=shutil.which(cross + 'gcc', path=env['PATH']) or cross + 'gcc')
    flags = '-O2'
    ada_flags = flags
    if architecture:
        env['CC'] = '/usr/bin/clang -arch ' + architecture
        flags += f' -mmacosx-version-min={deployment}'
        ada_flags = flags
        env['MACOSX_DEPLOYMENT_TARGET'] = deployment
        env['SDKROOT'] = run('xcrun', '--show-sdk-path', capture_output=True, text=True).stdout.strip()
        flags += ' -isysroot ' + env['SDKROOT']
        # Current Apple SDK tools are host-only. A Rosetta-hosted GNAT must
        # invoke the assembler and linker using the host architecture.
        wrappers = directory / 'host-tools'
        wrappers.mkdir(exist_ok=True)
        for name in ('as', 'ld', 'ld.gold'):
            wrapper = wrappers / name
            wrapper.write_text('#!/bin/sh\nexec /usr/bin/arch -' +
                               platform.machine() + ' /usr/bin/' + name.split('.')[0] + ' "$@"\n')
            wrapper.chmod(0o755)
        env['COMPILER_PATH'] = str(wrappers)
        flags += ' -B' + str(wrappers) + '/ -fuse-ld=gold'
    env['CFLAGS'] = flags
    env['ADA_FLAGS'] = ada_flags
    env['LDFLAGS'] = flags + (' -Wl,-headerpad_max_install_names' if architecture else '')
    stage = directory / 'install'
    run('sh', source / 'configure', '--disable-libghdl', '--enable-synth',
        '--prefix=' + str(stage), cwd=directory, env=env)
    # Use upstream analysis/synthesis with an entry point that requires no
    # simulation backend, executable-code generation or external linker.
    helper = directory / 'lincupl.mk'
    helper.write_text('''lincupl-ghdl: version.ads $(GRT_SYNTH_OBJS)
\t$(GNATMAKE) -j''' + str(jobs) + ''' $(GHDL_COMMON_INCFLAGS) -aI$(srcdir)/src/ghdldrv $(GNATFLAGS) lincupl_ghdl -o ghdl$(EXEEXT) $(GNAT_BARGS) -largs $(GRT_SYNTH_OBJS) $(LDFLAGS) $(subst @,$(GRTSRCDIR),$(GRT_EXEC_OPTS)) -static-libgcc
lincupl-libraries: lincupl-ghdl
\t$(MAKE) -f $(srcdir)/libraries/Makefile.inc $(LIBVHDL_FLAGS_TO_PASS) GHDL="$(PWD)/ghdl$(EXEEXT)" GHDL_FLAGS="" VHDL_COPY_OBJS=no vhdl.libs.all
''')
    target = 'lincupl-ghdl' if windows_libraries else 'lincupl-libraries'
    run('make', '-f', 'Makefile', '-f', helper.name, f'-j{jobs}', target, cwd=directory, env=env)
    stage.mkdir(exist_ok=True)
    (stage / 'bin').mkdir(exist_ok=True)
    for old_library in (stage / 'bin').glob('libgcc_s*.dylib'):
        old_library.unlink()
    suffix = '.exe' if windows_libraries or os.name == 'nt' else ''
    shutil.copy2(directory / ('ghdl' + suffix), stage / 'bin' / ('ghdl' + suffix))
    shutil.copytree(windows_libraries or directory / 'lib', stage / 'lib', dirs_exist_ok=True)
    return stage


def relocate_macos(stage, compiler_prefix):
    pending = [stage / 'bin/ghdl']
    seen = set()
    while pending:
        binary = pending.pop()
        if binary.name in seen:
            continue
        seen.add(binary.name)
        report = run('otool', '-L', binary, capture_output=True, text=True).stdout
        for line in report.splitlines()[1:]:
            library = line.strip().split(' (', 1)[0]
            if library.startswith(('/usr/lib/', '/System/Library/')):
                continue
            name = Path(library).name
            destination = stage / 'bin' / name
            if not destination.exists():
                candidates = [Path(library)] if Path(library).is_absolute() else []
                candidates += list(compiler_prefix.rglob(name))
                original = next((path for path in candidates if path.is_file()), None)
                if not original:
                    raise RuntimeError(f'Cannot locate GHDL runtime library {library}')
                shutil.copy2(original.resolve(), destination)
                run('install_name_tool', '-id', '@loader_path/' + name, destination)
                pending.append(destination)
            run('install_name_tool', '-change', library, '@loader_path/' + name, binary)


def verify_dependencies(prefix, metadata):
    if metadata['target'] == 'Darwin':
        version = lambda value: tuple((list(map(int, value.split('.'))) + [0, 0])[:3])
        for binary in (prefix / 'bin').iterdir():
            arches = set(run('lipo', '-archs', binary, capture_output=True, text=True).stdout.split())
            if arches != set(metadata['macos_architectures']):
                raise RuntimeError(f'Incorrect architectures in {binary}: {arches}')
            commands = run('otool', '-l', binary, capture_output=True, text=True).stdout
            minimums = re.findall(r'\bminos (\d+(?:\.\d+)*)', commands)
            minimums += re.findall(r'cmd LC_VERSION_MIN_MACOSX\n\s*cmdsize \d+\n\s*version (\S+)', commands)
            if len(minimums) != len(arches) or any(version(v) > version(metadata['macos_deployment_target']) for v in minimums):
                raise RuntimeError(f'Invalid macOS deployment target in {binary}: {minimums}')
            for line in run('otool', '-L', binary, capture_output=True, text=True).stdout.splitlines():
                if not line.startswith('\t'):
                    continue
                dependency = line.strip().split(' (', 1)[0]
                if dependency.startswith(('/usr/lib/', '/System/Library/')):
                    continue
                if not dependency.startswith('@loader_path/') or not (binary.parent / dependency[len('@loader_path/'):]).is_file():
                    raise RuntimeError(f'Unbundled GHDL dependency in {binary}: {dependency}')
    elif metadata['target'] == 'Windows':
        from build_yosys_native import verify_dependencies as verify_windows
        verify_windows(prefix, metadata)


def verify_permissions(prefix):
    if os.name == 'nt':
        return
    for path in chain((prefix,), prefix.rglob('*')):
        mode = path.stat().st_mode
        executable = stat.S_ISDIR(mode) or (
            path.parent == prefix / 'bin' and path.name in ('ghdl', 'ghdl.exe'))
        required = 0o555 if executable else 0o444
        if mode & required != required:
            raise RuntimeError(f'GHDL runtime lacks public read'
                               f'{"/execute" if executable else ""} permissions: '
                               f'{path} (mode {stat.S_IMODE(mode):04o})')


def publish_runtime(runtime, prefix):
    prefix.mkdir(parents=True, exist_ok=True)
    shutil.copytree(runtime, prefix, dirs_exist_ok=True)
    # copytree also copies its root's mode. TemporaryDirectory is private,
    # but an installed runtime must be accessible after ownership changes.
    prefix.chmod(0o755)
    verify_permissions(prefix)


def smoke_test(prefix):
    suffix = '.exe' if (prefix / 'bin/ghdl.exe').exists() else ''
    with tempfile.TemporaryDirectory(prefix='lincupl ghdl ') as temporary:
        root = Path(temporary)
        runtime = root / "relocated runtime's $tools"
        shutil.copytree(prefix / 'bin', runtime / 'bin')
        shutil.copytree(prefix / 'lib', runtime / 'lib')
        program = runtime / ('bin/ghdl' + suffix)
        env = os.environ.copy()
        env.pop('GHDL_PREFIX', None)
        for standard in ('93', '08'):
            folder = root / standard
            folder.mkdir()
            (folder / 'library').mkdir()
            (folder / 'helper.vhd').write_text('package helper is constant DEFAULT_WIDTH:positive:=3; end package;\n')
            (folder / 'counter.vhd').write_text('''library ieee; use ieee.std_logic_1164.all; use ieee.numeric_std.all;
library utility; use utility.helper.all;
entity counter is generic(WIDTH:positive:=DEFAULT_WIDTH); port(clk,reset:in std_logic; q:out std_logic_vector(WIDTH-1 downto 0)); end;
architecture logic of counter is signal count:unsigned(WIDTH-1 downto 0); begin
process(clk) begin if rising_edge(clk) then if reset='1' then count<=(others=>'0'); else count<=count+1; end if; end if; end process;
q<=std_logic_vector(count); end;
''')
            run(program, '-a', '--std=' + standard, '--work=utility', '--workdir=library',
                'helper.vhd', cwd=folder, env=env)
            result = run(program, '--synth', '--std=' + standard, '--out=verilog',
                         '--lincupl-ports=counter.ports', '-Plibrary', '-gWIDTH=4',
                         'counter.vhd', '-e', 'counter', 'logic',
                         cwd=folder, env=env, capture_output=True, text=True)
            if 'module counter' not in result.stdout or '[3:0] q' not in result.stdout:
                raise RuntimeError('Relocated GHDL did not synthesize the generic counter')
            ports = (folder / 'counter.ports').read_text()
            if not ports.startswith('LINCUPL_VHDL_PORTS\t1\nTOP\tcounter\n') or \
                    'PORT\tq\toutput\tvector\t3\t0\n' not in ports:
                raise RuntimeError('Relocated GHDL lost the elaborated port metadata')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work', type=Path, default=ROOT / 'build/ghdl-native')
    parser.add_argument('--prefix', type=Path)
    parser.add_argument('--gnat-prefix', type=Path)
    parser.add_argument('--windows-cross', action='store_true',
                        help='cross-build standalone Windows executables on Linux')
    parser.add_argument('--jobs', type=int, default=4)
    parser.add_argument('--macos-architectures', nargs='+', choices=['arm64', 'x86_64'], default=['arm64', 'x86_64'])
    parser.add_argument('--macos-deployment-target', default='13.0')
    parser.add_argument('--test-prefix', type=Path)
    args = parser.parse_args()
    if args.test_prefix:
        prefix = args.test_prefix.resolve()
        verify_permissions(prefix)
        verify_dependencies(prefix, json.loads((prefix / 'lincupl-ghdl.json').read_text()))
        smoke_test(prefix)
        return
    if args.windows_cross and platform.system() != 'Linux':
        parser.error('--windows-cross requires a Linux host and MinGW GNAT')
    work = args.work.resolve()
    prefix = (args.prefix or work / 'install').resolve()
    if prefix.exists() and any(prefix.iterdir()) and not (prefix / 'lincupl-ghdl.json').is_file():
        raise RuntimeError(f'Refusing nonempty directory without GHDL runtime metadata: {prefix}')
    source, archive = fetch_source(work)
    apply_port_adapter(source)
    target = 'Windows' if args.windows_cross else platform.system()
    architectures = args.macos_architectures if target == 'Darwin' else [None]
    stages = []
    windows_libraries = None
    if args.windows_cross:
        # Standard libraries contain portable VHDL sources and analysis
        # catalogs. Generate them with a runnable host compiler first.
        host = build_one(source, work / 'build-host', args.gnat_prefix,
                         args.jobs, None, args.macos_deployment_target)
        windows_libraries = host / 'lib'
    for arch in architectures:
        compiler = macos_gnat(work, arch) if arch else args.gnat_prefix
        stage = build_one(source, work / ('build-' + (arch or target + '-' + ('x86_64' if args.windows_cross else platform.machine()))), compiler,
                          args.jobs, arch, args.macos_deployment_target, windows_libraries)
        if arch:
            relocate_macos(stage, compiler)
        stages.append(stage)
    with tempfile.TemporaryDirectory(prefix='runtime-', dir=work) as temporary:
        runtime = Path(temporary)
        shutil.copytree(stages[0] / 'lib', runtime / 'lib')
        (runtime / 'bin').mkdir()
        for binary in (stages[0] / 'bin').iterdir():
            if len(stages) > 1:
                run('lipo', '-create', *(stage / 'bin' / binary.name for stage in stages),
                    '-output', runtime / 'bin' / binary.name)
            else:
                shutil.copy2(binary, runtime / 'bin' / binary.name)
            if architectures[0]:
                run('codesign', '--force', '--sign', '-', runtime / 'bin' / binary.name)
        bundle_sources(source, archive, runtime / 'sources',
                       ('packaging/ghdl/ports.patch', 'packaging/ghdl/lincupl_ports.ads',
                        'packaging/ghdl/lincupl_ports.adb',
                        'packaging/ghdl/lincupl_analysis.ads',
                        'packaging/ghdl/lincupl_analysis.adb',
                        'packaging/ghdl/lincupl_ghdl.adb'))
        shutil.copy2(runtime / 'sources/LICENSES.txt', runtime / 'LICENSES.txt')
        metadata = {'version': VERSION, 'commit': COMMIT, 'backend': 'analysis-synthesis',
                    'target': target, 'macos_architectures': args.macos_architectures,
                    'macos_deployment_target': args.macos_deployment_target}
        (runtime / 'lincupl-ghdl.json').write_text(json.dumps(metadata, indent=2) + '\n')
        verify_dependencies(runtime, metadata)
        if not args.windows_cross:
            smoke_test(runtime)
        publish_runtime(runtime, prefix)
    print(f'Built GHDL {VERSION}: {prefix}')


if __name__ == '__main__':
    main()
