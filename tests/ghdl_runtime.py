#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check native runtime permissions before system-wide installation."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import build_ghdl_native as ghdl


@unittest.skipIf(os.name == 'nt', 'POSIX installation permissions')
class RuntimePermissionsTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='ghdl permissions ')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.runtime = self.root / 'private runtime'
        self.runtime.mkdir(mode=0o700)
        for directory in ('bin', 'lib/ghdl/ieee/v08', 'sources'):
            (self.runtime / directory).mkdir(parents=True)
        files = {
            'bin/ghdl': '#!/bin/sh\nexit 0\n',
            'bin/libgnat.dylib': 'runtime library\n',
            'lib/ghdl/ieee/v08/ieee-obj08.cf': 'library catalog\n',
            'fusecraft-ghdl.json': '{}\n',
            'sources/LICENSES.txt': 'runtime notices\n',
        }
        for name, contents in files.items():
            path = self.runtime / name
            path.write_text(contents)
            path.chmod(0o755 if name == 'bin/ghdl' else 0o644)
        self.prefix = self.root / 'install'

    def test_publication_replaces_the_private_root_mode(self):
        self.prefix.mkdir(mode=0o755)
        shutil.copytree(self.runtime, self.prefix, dirs_exist_ok=True)
        self.assertEqual(self.prefix.stat().st_mode & 0o777, 0o700)
        with self.assertRaisesRegex(RuntimeError, 'public read/execute permissions'):
            ghdl.verify_permissions(self.prefix)
        ghdl.publish_runtime(self.runtime, self.prefix)
        self.assertEqual(self.prefix.stat().st_mode & 0o777, 0o755)
        self.assertEqual(self.runtime.stat().st_mode & 0o777, 0o700)
        for original in self.runtime.rglob('*'):
            if original.is_file():
                copied = self.prefix / original.relative_to(self.runtime)
                self.assertEqual(copied.read_bytes(), original.read_bytes())
                self.assertEqual(copied.stat().st_mode, original.stat().st_mode)

    def test_validation_rejects_private_data_and_nonexecutable_helpers(self):
        ghdl.publish_runtime(self.runtime, self.prefix)
        for name, mode in (('lib/ghdl', 0o700), ('fusecraft-ghdl.json', 0o600),
                           ('sources/LICENSES.txt', 0o600), ('bin/libgnat.dylib', 0o600),
                           ('bin/ghdl', 0o644)):
            with self.subTest(path=name):
                path = self.prefix / name
                original = path.stat().st_mode
                try:
                    path.chmod(mode)
                    with self.assertRaisesRegex(RuntimeError, 'permissions'):
                        ghdl.verify_permissions(self.prefix)
                finally:
                    path.chmod(original)

    def test_prefix_command_rejects_the_private_root_before_loading_metadata(self):
        result = subprocess.run([sys.executable, str(ROOT / 'tools/build_ghdl_native.py'),
                                 '--test-prefix', str(self.runtime)],
                                capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('public read/execute permissions', result.stderr)

    def test_cmake_install_preserves_public_runtime_permissions(self):
        ghdl.publish_runtime(self.runtime, self.prefix)
        project = self.root / 'project'
        project.mkdir()
        (project / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.21)
project(runtime_permissions NONE)
install(DIRECTORY "${RUNTIME_PREFIX}/" DESTINATION share/fusecraft/ghdl
        USE_SOURCE_PERMISSIONS)
''')
        build, stage = self.root / 'build', self.root / 'staged install'
        subprocess.run(['cmake', '-S', str(project), '-B', str(build),
                        '-DRUNTIME_PREFIX=' + str(self.prefix)],
                       check=True, capture_output=True, text=True)
        subprocess.run(['cmake', '--install', str(build), '--prefix', str(stage)],
                       check=True, capture_output=True, text=True)
        installed = stage / 'share/fusecraft/ghdl'
        ghdl.verify_permissions(installed)
        self.assertEqual(installed.stat().st_mode & 0o777, 0o755)
        self.assertEqual((installed / 'bin/ghdl').stat().st_mode & 0o777, 0o755)
        self.assertEqual((installed / 'fusecraft-ghdl.json').stat().st_mode & 0o777, 0o644)
        subprocess.run([str(installed / 'bin/ghdl')], check=True)


if __name__ == '__main__':
    unittest.main()
