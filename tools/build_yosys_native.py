#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Build and test a relocatable Yosys synthesis runtime without source patches."""
import argparse
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import tempfile

from yosys_source import ROOT, RELEASE, VERSION, COMMIT, fetch_source, bundle_sources


def run(*args, **kwargs):
    print('+', ' '.join(map(str, args)), flush=True)
    return subprocess.run(list(map(str, args)), check=True, **kwargs)


def windows_imports(path):
    dumpbin = shutil.which('dumpbin')
    if not dumpbin and os.name == 'nt':
        installer = Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)'))
        locator = installer / 'Microsoft Visual Studio/Installer/vswhere.exe'
        if locator.is_file():
            installation = run(locator, '-latest', '-products', '*', '-requires',
                               'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
                               '-property', 'installationPath', capture_output=True,
                               text=True).stdout.strip()
            candidates = sorted(Path(installation).glob('VC/Tools/MSVC/*/bin/Hostx64/x64/dumpbin.exe'))
            if candidates:
                dumpbin = candidates[-1]
    if dumpbin:
        report = run(dumpbin, '/nologo', '/DEPENDENTS', path,
                     capture_output=True, text=True).stdout
        result = set(re.findall(r'^\s+([^\s]+\.dll)\s*$', report.lower(), re.MULTILINE))
    else:
        objdump = shutil.which('llvm-objdump') or shutil.which('objdump')
        if not objdump:
            raise RuntimeError('A PE dependency reader (dumpbin or objdump) is required')
        report = run(objdump, '-p', path, capture_output=True, text=True).stdout
        result = {line.split('DLL Name:', 1)[1].strip().lower()
                  for line in report.splitlines() if 'DLL Name:' in line}
    if not result:
        raise RuntimeError(f'No Windows runtime imports could be inspected: {path}')
    return result


def verify_dependencies(prefix, metadata):
    binaries = [path for path in (prefix / 'bin').iterdir() if path.is_file()]
    if metadata['target'] == 'Windows':
        system = {'kernel32.dll', 'msvcrt.dll', 'advapi32.dll', 'user32.dll',
                  'ws2_32.dll', 'shell32.dll', 'ole32.dll', 'bcrypt.dll',
                  'ntdll.dll', 'ucrtbase.dll', 'shlwapi.dll', 'rpcrt4.dll',
                  'version.dll', 'crypt32.dll', 'secur32.dll', 'winmm.dll'}
        bundled = {path.name.lower() for path in binaries if path.suffix.lower() == '.dll'}
        for path in binaries:
            if path.suffix.lower() not in ('.exe', '.dll'):
                continue
            imports = windows_imports(path)
            unexpected = {name for name in imports
                          if name.startswith(('msys-', 'cygwin')) or
                          (name not in system and name not in bundled and
                           not name.startswith(('api-ms-win-', 'ext-ms-win-')))}
            if unexpected:
                raise RuntimeError(f'Unbundled Windows runtime dependencies in {path}: {sorted(unexpected)}')
    elif metadata['target'] == 'Darwin':
        wanted = set(metadata['macos_architectures'])
        version = lambda value: tuple((list(map(int, value.split('.'))) + [0, 0])[:3])
        baseline = version(metadata['macos_deployment_target'])
        for path in binaries:
            arches = set(run('lipo', '-archs', path, capture_output=True, text=True).stdout.split())
            if arches != wanted:
                raise RuntimeError(f'Unexpected macOS architectures in {path}: {sorted(arches)}')
            commands = run('otool', '-l', path, capture_output=True, text=True).stdout
            minimums = re.findall(r'\bminos (\d+(?:\.\d+)*)', commands)
            minimums += re.findall(r'cmd LC_VERSION_MIN_MACOSX\n\s*cmdsize \d+\n\s*version (\S+)', commands)
            if len(minimums) != len(arches) or any(version(v) > baseline for v in minimums):
                raise RuntimeError(f'Invalid macOS deployment targets in {path}: {minimums}')
            report = run('otool', '-L', path, capture_output=True, text=True).stdout
            for line in report.splitlines():
                if line.startswith('\t') and not line.strip().startswith(('/usr/lib/', '/System/Library/')):
                    raise RuntimeError(f'External macOS runtime dependency in {path}: {line.strip()}')


def smoke_test(prefix):
    suffix = '.exe' if (prefix / 'bin/yosys.exe').is_file() else ''
    with tempfile.TemporaryDirectory(prefix='fusecraft yosys ') as directory:
        root = Path(directory)
        runtime = root / "relocated runtime's $tools"
        shutil.copytree(prefix / 'bin', runtime / 'bin')
        shutil.copytree(prefix / 'share/yosys', runtime / 'share/yosys')
        (root / 'input.v').write_text('module counter(input clk, input en, output reg [3:0] q);\n'
                                    'always @(posedge clk) if (en) q <= q + 1;\nendmodule\n')
        (root / 'synth.ys').write_text('read_verilog input.v\nhierarchy -check -top counter\n'
                                     'synth -flatten -noabc -nofsm\ndffunmap\n'
                                     'clean\ncheck -noinit -assert\nwrite_edif -attrprop output.edf\n')
        run(runtime / ('bin/yosys' + suffix), '-Q', '-T', '-s', 'synth.ys', cwd=root)
        result = (root / 'output.edf').read_text()
        if '$_DFF_P_' not in result or '(design counter' not in result:
            raise RuntimeError('Relocated Yosys did not synthesize the counter')


def validate_prefix(prefix):
    if not prefix.exists():
        return
    if not prefix.is_dir():
        raise RuntimeError(f'Yosys runtime prefix is not a directory: {prefix}')
    if not any(prefix.iterdir()):
        return
    try:
        metadata = json.loads((prefix / 'fusecraft-yosys.json').read_text())
    except (OSError, ValueError):
        metadata = {}
    if not isinstance(metadata, dict) or not all(
            key in metadata for key in ('version', 'commit', 'target')):
        raise RuntimeError(f'Refusing nonempty prefix without a FuseCraft Yosys runtime: {prefix}')


def publish_runtime(runtime, prefix):
    # The prefix may already contain a runtime. Only replace the files this
    # bundle supplies; never prune unrelated bin, include or lib entries.
    validate_prefix(prefix)
    prefix.mkdir(parents=True, exist_ok=True)
    for name in ('bin', 'share/yosys', 'sources'):
        shutil.copytree(runtime / name, prefix / name, dirs_exist_ok=True)
    shutil.copy2(runtime / 'fusecraft-yosys.json', prefix / 'fusecraft-yosys.json')


def macos_parser_options(prefixes=(Path('/opt/homebrew'), Path('/usr/local'))):
    options = []
    for name in ('bison', 'flex'):
        for prefix in prefixes:
            package = prefix / 'opt' / name
            executable = package / 'bin' / name
            if not executable.is_file():
                continue
            options.append(f'-D{name.upper()}_EXECUTABLE={executable}')
            if name == 'flex':
                # Apple's Flex has a different C++ lexer API despite using
                # the same version number. Use one installation's generator
                # and header together instead of falling back to another ABI.
                include = package / 'include'
                if not (include / 'FlexLexer.h').is_file():
                    raise RuntimeError(f'Missing FlexLexer.h for {executable}')
                options.append(f'-DFLEX_INCLUDE_DIR={include}')
            break
    return options


def windows_parser_options():
    options = []
    for name in ('bison', 'flex'):
        tool = shutil.which('win_' + name) or shutil.which(name)
        if tool:
            # PATHEXT commonly makes shutil.which return .EXE. FindFLEX
            # matches that suffix against win_flex.exe's version output
            # case-sensitively, although Windows paths ignore this casing.
            tool = re.sub(r'\.exe$', '.exe', tool, flags=re.IGNORECASE)
            options.append(f'-D{name.upper()}_EXECUTABLE={tool}')
    return options


def build_runtime(args, work, stage, runtime):
    source, archive = fetch_source(work / 'download')
    build = work / 'build'
    env = os.environ.copy()
    # A release archive has its own version record. Never inherit the parent
    # application's Git metadata when the source is extracted inside it.
    env['GIT_CEILING_DIRECTORIES'] = str(work)
    # Keep the compiled fallback data path stable across temporary installs;
    # the executable's relative lookup is verified after relocation below.
    options = ['-DCMAKE_BUILD_TYPE=Release', f'-DCMAKE_INSTALL_PREFIX={work / "install"}',
               '-DBUILD_SHARED_LIBS=OFF', '-DYOSYS_USE_BUNDLED_LIBS=ON',
               '-DYOSYS_ENABLE_UNIT_TESTS=OFF', '-DYOSYS_ENABLE_HOMEBREW=OFF',
               '-DCMAKE_DISABLE_FIND_PACKAGE_Git=ON', '-DYOSYS_INSTALL_LIBRARY=OFF']
    for feature in ('READLINE', 'EDITLINE', 'TCL', 'LIBFFI', 'ZLIB', 'SLANG', 'ABC'):
        options.append(f'-DYOSYS_WITHOUT_{feature}=ON')
    if platform.system() == 'Darwin':
        options += [f'-DCMAKE_OSX_DEPLOYMENT_TARGET={args.macos_deployment_target}',
                    '-DCMAKE_OSX_ARCHITECTURES=' + ';'.join(args.macos_architectures)]
        options += macos_parser_options()
    if os.name == 'nt':
        options += ['-G', 'Visual Studio 17 2022', '-A', 'x64',
                    '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded',
                    # Match the installed share/yosys layout when locating
                    # technology maps relative to the relocated executable.
                    '-DCMAKE_CXX_FLAGS=/DYOSYS_WIN32_UNIX_DIR']
        options += windows_parser_options()
    else:
        options += ['-G', 'Ninja']
    run('cmake', '-S', source, '-B', build, *options, env=env)
    run('cmake', '--build', build, '--config', 'Release', '--parallel', args.jobs, env=env)
    run('cmake', '--install', build, '--config', 'Release', '--prefix', stage, env=env)
    # Select the runtime from a private upstream install. Development headers,
    # libraries and helper scripts stay in the temporary staging directory.
    (runtime / 'bin').mkdir(parents=True)
    executable = 'yosys.exe' if os.name == 'nt' else 'yosys'
    shutil.copy2(stage / 'bin' / executable, runtime / 'bin' / executable)
    shutil.copytree(stage / 'share/yosys', runtime / 'share/yosys')
    bundle_sources(source, archive, runtime / 'sources')
    metadata = {
        'version': VERSION, 'release': RELEASE, 'commit': COMMIT, 'target': platform.system(),
        'abc': False,
        'macos_deployment_target': args.macos_deployment_target,
        'macos_architectures': args.macos_architectures,
    }
    (runtime / 'fusecraft-yosys.json').write_text(json.dumps(metadata, indent=2) + '\n')
    verify_dependencies(runtime, metadata)
    smoke_test(runtime)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work', type=Path, default=ROOT / 'build/yosys-native')
    parser.add_argument('--prefix', type=Path)
    parser.add_argument('--test-prefix', type=Path)
    parser.add_argument('--jobs', type=int, default=min(4, os.cpu_count() or 1))
    parser.add_argument('--macos-architectures', nargs='+', default=['arm64', 'x86_64'],
                        choices=('arm64', 'x86_64'))
    parser.add_argument('--macos-deployment-target', default='13.0')
    args = parser.parse_args()
    if args.test_prefix:
        prefix = args.test_prefix.resolve()
        verify_dependencies(prefix, json.loads((prefix / 'fusecraft-yosys.json').read_text()))
        smoke_test(prefix)
        return
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    work = args.work.resolve()
    prefix = (args.prefix or work / 'install').resolve()
    validate_prefix(prefix)
    work.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='install-', dir=work) as directory:
        temporary = Path(directory)
        build_runtime(args, work, temporary / 'upstream', temporary / 'runtime')
        publish_runtime(temporary / 'runtime', prefix)
    print(f'Built Yosys {VERSION}: {prefix}')


if __name__ == '__main__':
    main()
