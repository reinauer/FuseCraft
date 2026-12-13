#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Pinned complete Yosys release sources and their bundled notices."""
import hashlib
import json
from pathlib import Path
import shutil
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
RELEASE = '0.71'
# The complete release archive identifies a post-release commit. Preserve
# that distinction instead of reporting the exact browser build's version.
VERSION = RELEASE + '+post'
COMMIT = '5628c13240f670b97aaaca3d47940c4afb8ff572'
URL = 'https://github.com/YosysHQ/yosys/releases/download/v0.71/yosys.tar.gz'
SHA256 = '2ec7c2ee63bb9b4065d6d5fff2786a1455e834f90ede8eb1d47791153ebef2a5'


def fetch_source(work):
    if not hasattr(tarfile, 'data_filter'):
        raise RuntimeError('Building Yosys requires Python 3.12 or newer '
                           '(or a Python release with tarfile.data_filter).')
    work = Path(work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    archive = work / f'yosys-{RELEASE}.tar.gz'
    if not archive.exists():
        partial = archive.with_suffix('.partial')
        try:
            with urllib.request.urlopen(URL, timeout=180) as response, partial.open('wb') as output:
                shutil.copyfileobj(response, output)
            partial.replace(archive)
        finally:
            partial.unlink(missing_ok=True)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != SHA256:
        raise RuntimeError(f'Yosys source checksum mismatch: {archive}')
    source = work / 'source'
    if not source.exists():
        source.mkdir()
        with tarfile.open(archive) as package:
            package.extractall(source, filter='data')
    if not (source / 'CMakeLists.txt').is_file() or not (source / 'abc/src').is_dir():
        raise RuntimeError(f'Incomplete Yosys release sources: {source}')
    return source, archive


def bundle_sources(source, archive, destination):
    destination.mkdir(parents=True, exist_ok=True)
    shutil.copy2(archive, destination / archive.name)
    notices = []
    for path in sorted(source.rglob('*')):
        if path.is_file() and path.name.lower().startswith(('license', 'copying', 'copyright', 'notice')):
            notices.append(f'--- {path.relative_to(source)} ---\n\n' +
                           path.read_text(errors='replace'))
    (destination / 'LICENSES.txt').write_text('\n\n'.join(notices))
    for name in ('yosys_source.py', 'build_yosys_native.py'):
        shutil.copy2(ROOT / 'tools' / name, destination / name)
    (destination / 'source-manifest.json').write_text(json.dumps({
        'name': 'Yosys', 'version': VERSION, 'release': RELEASE, 'commit': COMMIT,
        'url': URL, 'sha256': SHA256, 'source': archive.name,
        'modifications': [],
    }, indent=2) + '\n')
