#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check native synthesis runtime installation without building Yosys."""
import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
spec = importlib.util.spec_from_file_location('build_yosys_native',
                                            ROOT / 'tools/build_yosys_native.py')
builder = importlib.util.module_from_spec(spec)
spec.loader.exec_module(builder)


class RuntimeInstallation(unittest.TestCase):
    def test_foreign_prefix_rejected_before_fetch(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            prefix = root / 'existing'
            for name in ('bin/tool', 'include/header.h', 'lib/library.a'):
                path = prefix / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(name)
            arguments = ['build_yosys_native.py', '--work', str(root / 'work'),
                         '--prefix', str(prefix)]
            with patch.object(sys, 'argv', arguments), \
                    patch.object(builder, 'fetch_source') as fetch, \
                    patch.object(builder, 'run') as run:
                with self.assertRaisesRegex(RuntimeError, 'Refusing nonempty prefix'):
                    builder.main()
                fetch.assert_not_called()
                run.assert_not_called()
            self.assertFalse((root / 'work').exists())
            for name in ('bin/tool', 'include/header.h', 'lib/library.a'):
                self.assertEqual((prefix / name).read_text(), name)

    def test_owned_runtime_update_preserves_unrelated_files(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            runtime, prefix = root / 'runtime', root / 'installed'
            metadata = {'version': 'test', 'commit': 'test', 'target': 'test'}
            for base in (runtime, prefix):
                base.mkdir()
                (base / 'fusecraft-yosys.json').write_text(json.dumps(metadata))
            for name in ('bin/yosys', 'share/yosys/simlib.v', 'sources/LICENSES.txt'):
                path = runtime / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text('new ' + name)
            for name in ('bin/other', 'include/header.h', 'lib/library.a'):
                path = prefix / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(name)
            (prefix / 'bin/yosys').write_text('old')
            builder.publish_runtime(runtime, prefix)
            for name in ('bin/other', 'include/header.h', 'lib/library.a'):
                self.assertEqual((prefix / name).read_text(), name)
            self.assertEqual((prefix / 'bin/yosys').read_text(), 'new bin/yosys')

    def test_malformed_ownership_record_is_not_accepted(self):
        with tempfile.TemporaryDirectory() as directory:
            prefix = Path(directory)
            for record in ('[]', 'null', '{}', 'invalid'):
                with self.subTest(record=record):
                    (prefix / 'fusecraft-yosys.json').write_text(record)
                    with self.assertRaisesRegex(RuntimeError, 'Refusing nonempty prefix'):
                        builder.validate_prefix(prefix)

    def test_macos_uses_matching_flex_generator_and_header(self):
        with tempfile.TemporaryDirectory() as directory:
            prefix = Path(directory)
            for name in ('opt/bison/bin/bison', 'opt/flex/bin/flex',
                         'opt/flex/include/FlexLexer.h'):
                path = prefix / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
            self.assertEqual(builder.macos_parser_options((prefix,)), [
                f'-DBISON_EXECUTABLE={prefix / "opt/bison/bin/bison"}',
                f'-DFLEX_EXECUTABLE={prefix / "opt/flex/bin/flex"}',
                f'-DFLEX_INCLUDE_DIR={prefix / "opt/flex/include"}'])
            (prefix / 'opt/flex/include/FlexLexer.h').unlink()
            with self.assertRaisesRegex(RuntimeError, 'Missing FlexLexer.h'):
                builder.macos_parser_options((prefix,))

    @unittest.skipUnless(shutil.which('cmake'), 'CMake is required')
    def test_windows_flex_version_matches_executable_suffix(self):
        tools = {name: f'C:/ProgramData/Chocolatey/bin/{name}.EXE'
                 for name in ('win_bison', 'win_flex')}
        with patch.object(builder.shutil, 'which', side_effect=tools.get):
            options = builder.windows_parser_options()
        self.assertEqual(options, [
            '-DBISON_EXECUTABLE=C:/ProgramData/Chocolatey/bin/win_bison.exe',
            '-DFLEX_EXECUTABLE=C:/ProgramData/Chocolatey/bin/win_flex.exe'])
        # Exercise the real FindFLEX module with the Windows binary's output.
        # Uppercase .EXE previously left FLEX_VERSION as the entire line.
        with tempfile.TemporaryDirectory() as directory:
            probe = Path(directory) / 'find-flex.cmake'
            probe.write_text('''cmake_minimum_required(VERSION 3.28)
function(execute_process)
  cmake_parse_arguments(PROCESS "" "OUTPUT_VARIABLE;ERROR_VARIABLE;RESULT_VARIABLE" "" ${ARGN})
  set(${PROCESS_OUTPUT_VARIABLE} "win_flex.exe 2.6.4" PARENT_SCOPE)
  set(${PROCESS_ERROR_VARIABLE} "" PARENT_SCOPE)
  set(${PROCESS_RESULT_VARIABLE} 0 PARENT_SCOPE)
endfunction()
find_package(FLEX 2.6 REQUIRED)
if(NOT FLEX_VERSION STREQUAL "2.6.4")
  message(FATAL_ERROR "Unexpected Flex version: ${FLEX_VERSION}")
endif()
''')
            result = subprocess.run(['cmake', *options, '-P', str(probe)],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == '__main__':
    unittest.main()
