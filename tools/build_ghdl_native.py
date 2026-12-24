#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Build a relocatable GHDL analysis, simulation and synthesis runtime."""
import argparse
import hashlib
from itertools import chain
import json
import os
from pathlib import Path
import platform
import re
import shutil
import stat
import subprocess
import tarfile
import tempfile

from ghdl_source import (ROOT, VERSION, COMMIT, SHA256, fetch_source, bundle_sources, download, extract,
                         apply_port_adapter, apply_names_patch)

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


BACKEND = 'interpretation-synthesis'
ENTRY = 'fusecraft_ghdl_native'
MODIFICATIONS = ('packaging/ghdl/ports.patch', 'packaging/ghdl/simulation.patch',
                 'packaging/ghdl/names.patch',
                 'packaging/ghdl/fusecraft_ports.ads', 'packaging/ghdl/fusecraft_ports.adb',
                 'packaging/ghdl/fusecraft_analysis.ads', 'packaging/ghdl/fusecraft_analysis.adb',
                 'packaging/ghdl/fusecraft_vcd.ads', 'packaging/ghdl/fusecraft_vcd.adb',
                 'packaging/ghdl/fusecraft_ghdl_native.adb')


def apply_simulation_patch(source):
    """Make the interpreting simulator the only simulation engine.

    Upstream's ghdlsimul driver defaults to the mcode JIT, which generates
    x86 code only, and still names two settings that GHDL 6.1 moved. The
    patch removes the JIT, so the same interpreter runs on every target
    and no executable memory is needed, and uses the current names, as
    the interpreting mode of ghdlrun does."""
    patch = ROOT / 'packaging/ghdl/simulation.patch'
    driver = source / 'src/ghdldrv/ghdlsimul.adb'
    stamp = source / '.fusecraft-simulation-patch.sha256'
    fingerprint = hashlib.sha256(patch.read_bytes()).hexdigest()
    if stamp.is_file() and stamp.read_text().strip() == fingerprint:
        return
    archive = source.parent / 'download' / f'ghdl-{VERSION}.tar.gz'
    if hashlib.sha256(archive.read_bytes()).hexdigest() != SHA256:
        raise RuntimeError('Cannot restore the GHDL simulation driver')
    with tarfile.open(archive) as package:
        member = next(m for m in package.getmembers()
                      if m.name.endswith('/src/ghdldrv/ghdlsimul.adb'))
        with package.extractfile(member) as original:
            driver.write_bytes(original.read())
    subprocess.run(['patch', '-p1', '-i', str(patch)], cwd=source, check=True)
    stamp.write_text(fingerprint + '\n')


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
    # Upstream analysis, synthesis and the interpreting simulator, as the
    # ghdl_simul target links them, with an entry point that requires no
    # executable-code generation or external linker at run time. Waveforms
    # come from fusecraft_vcd.adb; the interpreter's FST writer would need
    # zlib and is not linked.
    helper = directory / 'fusecraft.mk'
    helper.write_text('''FUSECRAFT_GRT_OBJS=$(GRT_C_OBJS) grt-cdynload.o
fusecraft-ghdl: GRT_FLAGS+=-DWITH_GNAT_RUN_TIME
fusecraft-ghdl: version.ads $(FUSECRAFT_GRT_OBJS) $(GRT_SRC_DEPS) force
\t$(GNATMAKE) -j''' + str(jobs) + ''' $(GHDL_SIMUL_INCFLAGS) $(GNATFLAGS) ''' + ENTRY + ''' -o ghdl$(EXEEXT) $(GNAT_BARGS) -largs $(FUSECRAFT_GRT_OBJS) $(LDFLAGS) $(subst @,$(GRTSRCDIR),$(GRT_EXTRA_LIB) $(GRT_EXEC_OPTS)) -static-libgcc
fusecraft-libraries: fusecraft-ghdl
\t$(MAKE) -f $(srcdir)/libraries/Makefile.inc $(LIBVHDL_FLAGS_TO_PASS) GHDL="$(PWD)/ghdl$(EXEEXT)" GHDL_FLAGS="" VHDL_COPY_OBJS=no vhdl.libs.all
''')
    target = 'fusecraft-ghdl' if windows_libraries else 'fusecraft-libraries'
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
        # The simulator's run-time library symbolizes backtraces with
        # DbgHelp, a Windows system library. Check the other imports as
        # for Yosys.
        import build_yosys_native as yosys
        imports = yosys.windows_imports
        yosys.windows_imports = lambda path: imports(path) - {'dbghelp.dll'}
        try:
            yosys.verify_dependencies(prefix, metadata)
        finally:
            yosys.windows_imports = imports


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


BENCH = '''library ieee; use ieee.std_logic_1164.all; use std.textio.all;
library utility; use utility.helper.all;
entity bench is generic(BREAK:boolean:=false); end;
architecture test of bench is
signal clk,reset:std_logic:='0'; signal q:std_logic_vector(DEFAULT_WIDTH downto 0);
begin
dut: entity work.counter generic map(WIDTH=>DEFAULT_WIDTH+1) port map(clk,reset,q);
process variable l:line; begin
reset<='1'; clk<='1'; wait for 5 ns; clk<='0'; wait for 5 ns; reset<='0';
for i in 1 to 18 loop clk<='1'; wait for 5 ns; clk<='0'; wait for 5 ns; end loop;
write(l,string'("count ")); for i in q'range loop write(l,std_logic'image(q(i))(2)); end loop; writeline(output,l);
assert q="0010" report "unexpected count" severity failure;
assert not BREAK report "requested failure" severity failure;
report "bench passed"; wait; end process; end;
'''


def simulation_test(program, folder, standard, env):
    """Analyze, elaborate and run a testbench using a library made by -a."""
    (folder / 'bench.vhd').write_text(BENCH)
    options = ['--std=' + standard, '-Plibrary']
    run(program, '-a', *options, 'counter.vhd', 'bench.vhd', cwd=folder, env=env)
    run(program, '-e', *options, 'bench', cwd=folder, env=env)
    for command in (['-r', *options, 'bench'], ['--elab-run', *options, 'bench']):
        result = run(program, *command, '--vcd=bench.vcd', cwd=folder, env=env,
                     capture_output=True, text=True)
        if 'count 0010' not in result.stdout or 'bench passed' not in result.stdout + result.stderr:
            raise RuntimeError(f'Relocated GHDL did not simulate the testbench: {result.stdout}{result.stderr}')
        waveform = (folder / 'bench.vcd').read_text()
        if not waveform.startswith('$version GHDL') or ' q [3:0] $end' not in waveform or \
                '$enddefinitions $end' not in waveform:
            raise RuntimeError('Relocated GHDL did not write the VCD file')
    failed = subprocess.run([str(program), '--elab-run', *options, 'bench', '-gBREAK=true'],
                            cwd=folder, env=env, capture_output=True, text=True)
    if failed.returncode == 0 or 'requested failure' not in failed.stdout + failed.stderr:
        raise RuntimeError('Relocated GHDL did not report a failed assertion')


def smoke_test(prefix):
    suffix = '.exe' if (prefix / 'bin/ghdl.exe').exists() else ''
    with tempfile.TemporaryDirectory(prefix='fusecraft ghdl ') as temporary:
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
                         '--fusecraft-ports=counter.ports', '-Plibrary', '-gWIDTH=4',
                         'counter.vhd', '-e', 'counter', 'logic',
                         cwd=folder, env=env, capture_output=True, text=True)
            if 'module counter' not in result.stdout or '[3:0] q' not in result.stdout:
                raise RuntimeError('Relocated GHDL did not synthesize the generic counter')
            ports = (folder / 'counter.ports').read_text()
            if not ports.startswith('FUSECRAFT_VHDL_PORTS\t1\nTOP\tcounter\n') or \
                    'PORT\tq\toutput\tvector\t3\t0\n' not in ports:
                raise RuntimeError('Relocated GHDL lost the elaborated port metadata')
            simulation_test(program, folder, standard, env)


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
        verify_dependencies(prefix, json.loads((prefix / 'fusecraft-ghdl.json').read_text()))
        smoke_test(prefix)
        return
    if args.windows_cross and platform.system() != 'Linux':
        parser.error('--windows-cross requires a Linux host and MinGW GNAT')
    work = args.work.resolve()
    prefix = (args.prefix or work / 'install').resolve()
    if prefix.exists() and any(prefix.iterdir()) and not (prefix / 'fusecraft-ghdl.json').is_file():
        raise RuntimeError(f'Refusing nonempty directory without GHDL runtime metadata: {prefix}')
    source, archive = fetch_source(work)
    apply_port_adapter(source)
    apply_names_patch(source)
    apply_simulation_patch(source)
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
        bundle_sources(source, archive, runtime / 'sources', MODIFICATIONS)
        shutil.copy2(runtime / 'sources/LICENSES.txt', runtime / 'LICENSES.txt')
        metadata = {'version': VERSION, 'commit': COMMIT, 'backend': BACKEND,
                    'target': target, 'macos_architectures': args.macos_architectures,
                    'macos_deployment_target': args.macos_deployment_target}
        (runtime / 'fusecraft-ghdl.json').write_text(json.dumps(metadata, indent=2) + '\n')
        verify_dependencies(runtime, metadata)
        if not args.windows_cross:
            smoke_test(runtime)
        publish_runtime(runtime, prefix)
    print(f'Built GHDL {VERSION}: {prefix}')


if __name__ == '__main__':
    main()
