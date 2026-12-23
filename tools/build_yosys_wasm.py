#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Stage a pinned, self-hosted YoWASP toolchain and its source/license materials."""
import argparse
import base64
import hashlib
import gzip
import io
import json
from pathlib import Path, PurePosixPath
import shutil
import tarfile
import urllib.request

VERSION = '0.71.1284'
PACKAGES = {
    'yosys': ('https://registry.npmjs.org/@yowasp/yosys/-/yosys-0.71.1284.tgz',
              'sEqbe2F1XgBk/pkykD8YBAF1/3BvyT6DgeJjzZEubo+piXAkFq/ih9WmXuplrpXtTQ6iHkQg6BbBxBgZYFfHWg=='),
    'runtime': ('https://registry.npmjs.org/@yowasp/runtime/-/runtime-11.0.72.tgz',
                '7G/MIu3O9x8V+zMV5LXXVztyzGnPiLKUBXltdvsppS3/btUAQtxfw4GQ1GSB+fUxN3Dd/IoBWjVNVyLXKlCg5w=='),
    'nanotar': ('https://registry.npmjs.org/nanotar/-/nanotar-0.2.0.tgz',
                '9ca1h0Xjvo9bEkE4UOxgAzLV0jHKe6LMaxo37ND2DAhhAtd0j8pR1Wxz+/goMrZO8AEZTWCmyaOsFI/W5AdpCQ=='),
    'jco': ('https://registry.npmjs.org/@bytecodealliance/jco/-/jco-1.39.0.tgz',
            'SiedCAjpkiI+AfK8nEdxqBi7EXbnpW17cASJ3TnRAW+87hltspp4PfMqBAsvQFjt7ePYyuwN8j4F/OBQe4ASmA=='),
}
# The release commit and its gitlinks match the binary package, independently
# of later upstream release-asset replacements.
SOURCES = [
    ('', 'yosys', 'YosysHQ/yosys',
     'b4c586fd37d0ec61bb38fc1a85fd6a2fde48fcd1',
     'ed9e4778250a2946f7e1c198d36ad9c41a384dea67094eaeb0e3ed98e09b4997'),
    ('abc', 'abc', 'YosysHQ/abc',
     '49fcbf728ce9a39ee8e097a2c5c4c73afab2566c',
     '5ff557d046a223b57267ca7b18e1d9ad842d055389fabbb7c512f641a4d66c01'),
    ('frontends/slang/lib', 'sv-elab', 'povik/sv-elab',
     '2cfcfbe388b1d8b32e4d31da3449db5bf747c00c',
     '2c9ca78832dc6e29f253789f4f07c86d25db43dac54a3ff34dc4c696b73d1a10'),
    ('libs/boost_regex', 'boost_regex', 'MikePopoloski/regex',
     '2b3ac0834f31086c6e3c0e0ceb8516e427d5c39d',
     '5674d9802e115d3ed12c9a1301716f7f0debabf46478449f1112e2a21e6eeecf'),
    ('libs/cxxopts', 'cxxopts', 'jarro2783/cxxopts',
     '4bf61f08697b110d9e3991864650a405b3dd515d',
     '6a198fdd59e95fe8d4e4ba2a5583e72e610e725192e9ccc2a06a23dfc8243a13'),
    ('libs/fmt', 'fmt', 'fmtlib/fmt',
     'a00f82c6b66dcae15503ba19c1598b2733057dea',
     '360099778b1bf7088769d07b51b59474450dfae3cd63c333d2e3f3903d666a52'),
    ('libs/slang', 'slang', 'MikePopoloski/slang',
     '42710c788ce76cd08ce2080773e0b8286c428a05',
     '418d6171c77150d887a8d2a0e3564a2abcc37190f393df60a79fd69cbfbcdad9'),
    ('libs/symfpu', 'symfpu', 'YosysHQ/symfpu',
     '5d5e50867437fe5cabd6ab5aad3b3808ec86701f',
     '8dbddea1d26cf04d0f320c57929829847835249985ae6992b08a78b088472f6e'),
    ('libs/tomlplusplus', 'tomlplusplus', 'marzer/tomlplusplus',
     'a43ad3787293f4a46b1d70c0924b5a25d10e79fc',
     '46995ddc5baff656a2d527d4329a382c14412f963fa0edf418319280e8435c40'),
]
ASSETS = {'bundle.js', 'yosys-resources.0.tar', 'yosys.core.wasm',
          'yosys.core2.wasm', 'yosys.core3.wasm', 'yosys.core4.wasm'}


def download(url, path, algorithm, expected):
    if path.exists() and hashlib.new(algorithm, path.read_bytes()).digest() == expected:
        return path
    path.parent.mkdir(parents=True, exist_ok=True)
    request = urllib.request.Request(url, headers={'User-Agent': 'FuseCraft-dependency-builder'})
    with urllib.request.urlopen(request, timeout=180) as response:
        content = response.read()
    if hashlib.new(algorithm, content).digest() != expected:
        raise ValueError(f'Dependency checksum mismatch: {url}')
    temporary = path.with_suffix(path.suffix + '.download')
    temporary.write_bytes(content)
    temporary.replace(path)
    return path


def member_path(member):
    path = PurePosixPath(member.name)
    if path.is_absolute() or '..' in path.parts or not member.isfile():
        return None
    return path


def stage(output, cache):
    output.mkdir(parents=True, exist_ok=True)
    materials = output / 'sources'
    materials.mkdir(exist_ok=True)
    notices = []
    manifest = {'package': '@yowasp/yosys', 'version': VERSION, 'dependencies': {}}
    for name, (url, checksum) in PACKAGES.items():
        archive = download(url, cache / url.rsplit('/', 1)[1], 'sha512', base64.b64decode(checksum))
        manifest['dependencies'][name] = {'url': url, 'sha512': checksum}
        # Keep the readable JavaScript packages with their original notices.
        if name != 'yosys':
            shutil.copyfile(archive, materials / archive.name)
        with tarfile.open(archive) as package:
            for member in package.getmembers():
                path = member_path(member)
                if path is None:
                    continue
                if name == 'yosys' and path.parent.as_posix() == 'package/gen' and path.name in ASSETS:
                    (output / path.name).write_bytes(package.extractfile(member).read())
                if path.name.lower().startswith(('license', 'copying', 'copyright', 'notice')):
                    notices.append((name + '/' + str(path), package.extractfile(member).read().decode('utf-8', 'replace')))
        if name == 'runtime':
            # YoWASP's generated launcher and its runtime share this notice.
            runtime_notice = next(text for path, text in notices if path.startswith('runtime/'))
            notices.append(('YoWASP Yosys launcher', runtime_notice))
    missing = ASSETS - {path.name for path in output.iterdir()}
    if missing:
        raise ValueError('Incomplete YoWASP package: ' + ', '.join(sorted(missing)))
    source_path = materials / 'yosys-0.71.tar.gz'
    source_manifest = []
    with source_path.open('wb') as raw, gzip.GzipFile(filename='', fileobj=raw, mode='wb', mtime=0) as zipped, tarfile.open(fileobj=zipped, mode='w') as combined:
        for prefix, name, repository, commit, checksum in SOURCES:
            url = f'https://codeload.github.com/{repository}/tar.gz/{commit}'
            source = download(url, cache / f'source-{name}.tar.gz', 'sha256', bytes.fromhex(checksum))
            source_manifest.append({'path': prefix, 'repository': repository,
                                    'commit': commit, 'url': url, 'sha256': checksum})
            with tarfile.open(source) as archive:
                for member in archive.getmembers():
                    path = member_path(member)
                    if path is None or len(path.parts) < 2:
                        continue
                    relative = PurePosixPath(*path.parts[1:])
                    target = PurePosixPath('yosys-0.71') / prefix / relative
                    content = archive.extractfile(member).read()
                    info = tarfile.TarInfo(str(target))
                    info.size, info.mode = len(content), member.mode
                    combined.addfile(info, io.BytesIO(content))
                    if path.name.lower().startswith(('license', 'copying', 'copyright', 'notice')):
                        notices.append((str(target), content.decode('utf-8', 'replace')))
        revision = (SOURCES[0][3] + '\n').encode()
        info = tarfile.TarInfo('yosys-0.71/.gitcommit')
        info.size = len(revision)
        combined.addfile(info, io.BytesIO(revision))
    manifest['source'] = {'path': 'sources/yosys-0.71.tar.gz', 'components': source_manifest}
    (output / 'LICENSES.txt').write_text('\n\n'.join(f'--- {name} ---\n\n{text}' for name, text in notices))
    (output / 'README.txt').write_text(
        f'YoWASP Yosys {VERSION}\n\n'
        'These tools execute locally in the browser worker. No design data is uploaded.\n'
        'The generated launcher and WebAssembly files are unmodified NPM package assets.\n'
        'Yosys and its bundled dependencies are included in sources/yosys-0.71.tar.gz.\n'
        'The runtime, nanotar and jco packages are supplied alongside it.\n'
        'Build recipes: https://codeberg.org/YoWASP/yosys\n'
        'Runtime source: https://codeberg.org/YoWASP/runtime-js\n'
        'The manifest records exact package URLs and checksums.\n'
        'See LICENSES.txt for the respective copyright and license notices.\n')
    manifest['assets'] = {path.relative_to(output).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
                          for path in sorted(output.rglob('*')) if path.is_file() and path.name != 'manifest.json'}
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--cache', type=Path)
    args = parser.parse_args()
    stage(args.output.resolve(), (args.cache or args.output.parent.parent / 'yosys-downloads').resolve())


if __name__ == '__main__':
    main()
