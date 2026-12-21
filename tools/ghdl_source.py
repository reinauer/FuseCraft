#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Pinned GHDL source archives and reproducible source materials."""
import hashlib
import gzip
import json
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
VERSION = '6.1.0'
COMMIT = '4422d603f1deb10841a554525a5732323438b698'
URL = f'https://codeload.github.com/ghdl/ghdl/tar.gz/{COMMIT}'
SHA256 = 'fd6b76100f535de3e064b6a20bd21c64681fec9e721a42a149f004fae22d4e75'
GCC_NOTICES = {
    'COPYING3': '8ceb4b9ee5adedde47b31e975c1d90c73ad27b6b165a1dcd80c7c545eb65b903',
    'COPYING.RUNTIME': '9d6b43ce4d8de0c878bf16b54d8e7a10d9bd42b75178153e3af6a815bdc90f74',
}


def download(url, destination, checksum):
    destination = Path(destination)
    destination.parent.mkdir(parents=True, exist_ok=True)
    if not destination.exists():
        partial = destination.with_suffix(destination.suffix + '.partial')
        try:
            with urllib.request.urlopen(url, timeout=180) as response, partial.open('wb') as output:
                shutil.copyfileobj(response, output)
            partial.replace(destination)
        finally:
            partial.unlink(missing_ok=True)
    if hashlib.sha256(destination.read_bytes()).hexdigest() != checksum:
        raise RuntimeError(f'GHDL build input checksum mismatch: {destination}')
    return destination


def extract(archive, destination):
    if not hasattr(tarfile, 'data_filter'):
        raise RuntimeError('GHDL packaging requires Python with tarfile.data_filter')
    destination = Path(destination)
    destination.mkdir(parents=True, exist_ok=True)
    with tarfile.open(archive) as package:
        package.extractall(destination, filter='data')


def fetch_source(work):
    work = Path(work).resolve()
    archive = download(URL, work / 'download' / f'ghdl-{VERSION}.tar.gz', SHA256)
    source = work / f'ghdl-{COMMIT}'
    if not source.exists():
        extract(archive, work)
    if not (source / 'configure').is_file() or not (source / 'src/synth').is_dir():
        raise RuntimeError(f'Incomplete GHDL sources: {source}')
    return source, archive


def apply_port_adapter(source):
    adapters = ROOT / 'packaging/ghdl'
    driver = source / 'src/ghdldrv'
    patch = adapters / 'ports.patch'
    stamp = source / '.lincupl-port-patch.sha256'
    fingerprint = hashlib.sha256(patch.read_bytes()).hexdigest()
    applied = '--lincupl-ports=' in (driver / 'ghdlsynth.adb').read_text()
    if applied and (not stamp.is_file() or stamp.read_text().strip() != fingerprint):
        # Refresh only files changed by the old adapter from the verified
        # archive. These are generated build-cache sources, not a checkout.
        archive = source.parent / 'download' / f'ghdl-{VERSION}.tar.gz'
        if hashlib.sha256(archive.read_bytes()).hexdigest() != SHA256:
            raise RuntimeError('Cannot refresh the cached GHDL port adapter')
        with tarfile.open(archive) as package:
            for name in ('ghdlsynth.ads', 'ghdlsynth.adb'):
                member = next(m for m in package.getmembers()
                              if m.name.endswith('/src/ghdldrv/' + name))
                with package.extractfile(member) as original:
                    (driver / name).write_bytes(original.read())
        applied = False
    if not applied:
        subprocess.run(['patch', '-p1', '-i', str(adapters / 'ports.patch')],
                       cwd=source, check=True)
        stamp.write_text(fingerprint + '\n')
    for path in adapters.glob('*.ad?'):
        shutil.copy2(path, driver / path.name)


def apply_names_patch(source):
    """Give GHDL's own nets Verilog names that no VHDL name can spell.

    Upstream writes the nets it creates as n<N>, or <prefix>_n<N>, in
    Verilog and VHDL alike, without checking them against the design's
    names, so a VHDL signal n2 or u_n2 is declared twice and tied to an
    unrelated net. names.patch writes them as _n<N> and <prefix>__n<N> in
    Verilog: a VHDL basic identifier neither starts with an underscore nor
    contains two in a row. The VHDL writer is unchanged."""
    patch = ROOT / 'packaging/ghdl/names.patch'
    name = 'src/synth/netlists-disp_common.adb'
    stamp = source / '.lincupl-names-patch.sha256'
    fingerprint = hashlib.sha256(patch.read_bytes()).hexdigest()
    if stamp.is_file() and stamp.read_text().strip() == fingerprint:
        return
    # Start from the verified archive's file, so a changed patch replaces
    # an older one in a cached source tree.
    archive = source.parent / 'download' / f'ghdl-{VERSION}.tar.gz'
    if hashlib.sha256(archive.read_bytes()).hexdigest() != SHA256:
        raise RuntimeError('Cannot restore the GHDL netlist writer')
    with tarfile.open(archive) as package:
        member = next(m for m in package.getmembers() if m.name.endswith('/' + name))
        with package.extractfile(member) as original:
            (source / name).write_bytes(original.read())
    subprocess.run(['patch', '-p1', '-i', str(patch)], cwd=source, check=True)
    stamp.write_text(fingerprint + '\n')


def bundle_sources(source, archive, destination, modifications=(), runtime_sources=None,
                   runtime_notices=()):
    destination = Path(destination).resolve()
    destination.mkdir(parents=True, exist_ok=True)
    shutil.copy2(archive, destination / archive.name)
    notices = []
    for path in sorted(source.rglob('*')):
        if path.is_file() and path.name.lower().startswith(('license', 'copying', 'copyright', 'notice')):
            notices.append(f'--- {path.relative_to(source)} ---\n\n' + path.read_text(errors='replace'))
    for name, checksum in GCC_NOTICES.items():
        path = download('https://raw.githubusercontent.com/gcc-mirror/gcc/releases/gcc-14.2.0/' + name,
                        archive.parent / name, checksum)
        shutil.copy2(path, destination / name)
        notices.append(f'--- GCC runtime: {name} ---\n\n' + path.read_text())
    for name, path in runtime_notices:
        target = destination / 'runtime-notices' / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, target)
        notices.append(f'--- {name} ---\n\n' + path.read_text())
    (destination / 'LICENSES.txt').write_text('\n\n'.join(notices))
    (destination / 'tools').mkdir(exist_ok=True)
    for name in ('ghdl_source.py', 'build_ghdl_native.py', 'build_ghdl_windows.py',
                 'build_ghdl_wasm.py', 'build_yosys_native.py', 'yosys_source.py'):
        if (ROOT / 'tools' / name).exists():
            shutil.copy2(ROOT / 'tools' / name, destination / 'tools' / name)
    if (ROOT / 'packaging/ghdl').is_dir():
        shutil.copytree(ROOT / 'packaging/ghdl', destination / 'packaging/ghdl', dirs_exist_ok=True)
    shutil.copy2(ROOT / 'LICENSE', destination / 'LICENSE')
    if runtime_sources:
        shutil.copytree(runtime_sources, destination / 'ada-runtime', dirs_exist_ok=True)
    (destination / 'source-manifest.json').write_text(json.dumps({
        'name': 'GHDL', 'version': VERSION, 'commit': COMMIT,
        'url': URL, 'sha256': SHA256, 'source': archive.name,
        'modifications': list(modifications),
    }, indent=2) + '\n')
    # The downloadable source archive is independently rebuildable: keep
    # tools/ and packaging/ in their original relative layout.
    complete = destination / f'ghdl-{VERSION}-sources.tar.gz'
    with tempfile.NamedTemporaryFile(dir=destination, suffix='.tar.gz', delete=False) as temporary:
        temporary_path = Path(temporary.name)
        try:
            with gzip.GzipFile(fileobj=temporary, mode='wb', filename='', mtime=0) as compressed:
                with tarfile.open(fileobj=compressed, mode='w') as package:
                    for path in sorted(destination.rglob('*')):
                        if path in (complete, temporary_path) or not path.is_file():
                            continue
                        info = package.gettarinfo(path, str(Path(f'ghdl-{VERSION}-sources') / path.relative_to(destination)))
                        info.uid = info.gid = info.mtime = 0
                        info.uname = info.gname = ''
                        with path.open('rb') as data:
                            package.addfile(info, data)
            temporary_path.chmod(0o644)
            temporary_path.replace(complete)
        finally:
            temporary_path.unlink(missing_ok=True)
