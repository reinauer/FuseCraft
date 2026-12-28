#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check distribution metadata before a signing identity is used."""
from copy import deepcopy
from datetime import datetime, timedelta, timezone
import hashlib
import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("macos_package", ROOT / "tools/macos-package.py")
package = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(package)


class SigningTests(unittest.TestCase):
    def test_macho_iterator_closes_files_before_yielding(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            binary = root / "iverilog"
            binary.write_bytes(bytes.fromhex("cafebabe") + b"code")
            opened = []
            original_open = Path.open

            def track_open(path, *args, **kwargs):
                stream = original_open(path, *args, **kwargs)
                opened.append(stream)
                return stream

            with patch.object(Path, "open", track_open):
                iterator = package.macho_files(root)
                try:
                    yielded = next(iterator)
                    self.assertEqual(yielded, binary)
                    self.assertEqual(len(opened), 1)
                    self.assertTrue(opened[0].closed)
                    target = root / "relocated"
                    yielded.rename(target)
                    self.assertTrue(target.is_file())
                finally:
                    iterator.close()

    def test_system_only_modules_need_no_framework_load_commands(self):
        path = Path("FuseCraft.app/Contents/Helpers/icarus-vvp.tgt")
        with patch.object(package, "architecture_rpaths", return_value={"arm64": set()}), \
                patch.object(package, "run") as run:
            package.update_framework_rpaths(path, uses_frameworks=False)
            run.assert_not_called()

    def test_framework_search_paths_replace_the_build_prefix(self):
        path = Path("FuseCraft.app/Contents/MacOS/fusecraft")
        paths = {"arm64": {"/build/qt/lib"}, "x86_64": {"/build/qt/lib"}}
        with patch.object(package, "architecture_rpaths", return_value=paths), \
                patch.object(package, "run") as run:
            package.update_framework_rpaths(path, uses_frameworks=True)
            self.assertEqual(run.call_args_list, [
                unittest.mock.call("install_name_tool", "-delete_rpath", "/build/qt/lib", path),
                unittest.mock.call("install_name_tool", "-add_rpath", "@executable_path/../Frameworks", path)])

    def test_icarus_bundle_excludes_compiler_development_archives(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            prefix, runtime = root / "prefix", root / "Contents/Resources/iverilog"
            helpers = root / "Contents/Helpers"
            expected = ("bin/iverilog", "bin/vvp", "lib/ivl/ivl",
                        "lib/ivl/ivlpp", "lib/ivl/system.vpi", "lib/ivl/vvp.tgt")
            for relative in (*expected, "bin/iverilog-vpi", "lib/libvpi.a"):
                path = prefix / relative
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(bytes.fromhex("cafebabe") + relative.encode())
            package.copy_icarus_runtime(prefix, runtime, helpers)
            self.assertEqual({path.relative_to(runtime).as_posix()
                              for path in runtime.rglob("*") if path.is_file()}, set(expected))
            for relative in expected:
                self.assertEqual((runtime / relative).read_bytes(), (prefix / relative).read_bytes())
                self.assertTrue((runtime / relative).is_symlink())
                self.assertFalse(Path((runtime / relative).readlink()).is_absolute())
                self.assertEqual((runtime / relative).resolve().parent, helpers.resolve())
            self.assertFalse(list(package.macho_files(runtime)))
            self.assertEqual(len(list(package.macho_files(helpers))), len(expected))

    def test_runtime_data_stays_outside_code_directories(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            prefix, runtime = root / "prefix", root / "Contents/Resources/iverilog"
            helpers = root / "Contents/Helpers"
            for relative in ("bin/iverilog", "bin/vvp", "lib/ivl/ivl"):
                path = prefix / relative
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(bytes.fromhex("cafebabe") + b"code")
            (prefix / "lib/ivl/vvp.conf").write_text("functor:cprop\n")
            package.copy_icarus_runtime(prefix, runtime, helpers)
            config = runtime / "lib/ivl/vvp.conf"
            self.assertFalse(config.is_symlink())
            self.assertEqual(config.read_text(), "functor:cprop\n")
            self.assertEqual({path.name for path in helpers.iterdir()},
                             {"icarus-iverilog", "icarus-vvp", "icarus-ivl"})

    def test_nested_simulator_executables_inherit_the_sandbox(self):
        contents = Path("FuseCraft.app/Contents")
        for relative in ("bin/iverilog", "bin/vvp", "lib/ivl/ivl", "lib/ivl/ivlpp", "lib/ivl/vhdlpp"):
            path = contents / "Helpers" / f"icarus-{Path(relative).name}"
            self.assertEqual(package.helper_identifier(contents, path, "org.lincupl.LinCUPL"),
                             f"org.lincupl.LinCUPL.icarus.{Path(relative).name}")
        for relative in ("lib/ivl/system.vpi", "lib/ivl/vvp.tgt"):
            self.assertIsNone(package.helper_identifier(contents, contents / "Helpers" / f"icarus-{Path(relative).name}",
                                                        "org.lincupl.LinCUPL"))

    def test_yosys_keeps_relocatable_data_and_sibling_abc_paths(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            prefix = root / "prefix"
            contents = root / "Original.app/Contents"
            runtime = contents / "Resources/share/fusecraft/yosys"
            for name in ("yosys", "yosys-abc"):
                path = prefix / "bin" / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(bytes.fromhex("cafebabe") + name.encode())
            data = prefix / "share/yosys"
            data.mkdir(parents=True)
            (data / "simlib.v").write_text("module test; endmodule\n")
            (prefix / "fusecraft-yosys.json").write_text('{"target":"Darwin"}\n')
            package.copy_yosys_runtime(prefix, runtime, contents / "Helpers")
            self.assertFalse(list(package.macho_files(runtime)))
            self.assertEqual(len(list(package.macho_files(contents / "Helpers"))), 2)
            moved = root / "Renamed app with spaces.app"
            contents.parent.rename(moved)
            runtime = moved / "Contents/Resources/share/fusecraft/yosys"
            real_binary = (runtime / "bin/yosys").resolve()
            self.assertEqual(real_binary.parent, (moved / "Contents/Helpers/yosys/bin").resolve())
            self.assertEqual((real_binary.parent / "yosys-abc").read_bytes(),
                             (prefix / "bin/yosys-abc").read_bytes())
            self.assertEqual((real_binary.parent / "../share/yosys/simlib.v").read_text(),
                             (data / "simlib.v").read_text())
            self.assertFalse(Path((runtime / "bin/yosys").readlink()).is_absolute())
            self.assertFalse(Path((real_binary.parent / "../share/yosys").readlink()).is_absolute())

    def test_synthesis_helpers_inherit_the_sandbox(self):
        contents = Path("FuseCraft.app/Contents")
        for name in ("yosys", "yosys-abc"):
            self.assertEqual(package.helper_identifier(contents,
                             contents / "Helpers/yosys/bin" / name, "org.lincupl.LinCUPL"),
                             f"org.lincupl.LinCUPL.synthesis.{name}")
        self.assertIsNone(package.helper_identifier(contents,
                          contents / "Helpers/yosys/share/yosys/simlib.v", "org.lincupl.LinCUPL"))
        self.assertEqual(package.helper_identifier(contents,
                         contents / "Helpers/ghdl/bin/ghdl", "org.lincupl.LinCUPL"),
                         "org.lincupl.LinCUPL.synthesis.ghdl")

    def test_ghdl_libraries_follow_a_renamed_bundle(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            prefix = root / "prefix"
            contents = root / "Original.app/Contents"
            runtime = contents / "Resources/share/fusecraft/ghdl"
            (prefix / "bin").mkdir(parents=True)
            (prefix / "bin/ghdl").write_bytes(bytes.fromhex("cafebabe") + b"ghdl")
            library = prefix / "lib/ghdl/ieee/v08"
            library.mkdir(parents=True)
            (library / "ieee-obj08.cf").write_text("compiled library\n")
            (prefix / "fusecraft-ghdl.json").write_text('{"target":"Darwin"}\n')
            package.copy_ghdl_runtime(prefix, runtime, contents / "Helpers")
            self.assertFalse(list(package.macho_files(runtime)))
            self.assertEqual(len(list(package.macho_files(contents / "Helpers"))), 1)
            moved = root / "Renamed VHDL app.app"
            contents.parent.rename(moved)
            runtime = moved / "Contents/Resources/share/fusecraft/ghdl"
            real_binary = (runtime / "bin/ghdl").resolve()
            self.assertEqual(real_binary.parent,
                             (moved / "Contents/Helpers/ghdl/bin").resolve())
            self.assertEqual((real_binary.parent / "../lib/ghdl/ieee/v08/ieee-obj08.cf").read_text(),
                             "compiled library\n")
            self.assertFalse(Path((runtime / "bin/ghdl").readlink()).is_absolute())
            self.assertFalse(Path((real_binary.parent / "../lib").readlink()).is_absolute())

    def test_yosys_runtime_does_not_require_unused_abc(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            prefix, runtime = root / "prefix", root / "Contents/Resources/yosys"
            (prefix / "bin").mkdir(parents=True)
            (prefix / "bin/yosys").write_bytes(bytes.fromhex("cafebabe") + b"code")
            (prefix / "share/yosys").mkdir(parents=True)
            (prefix / "share/yosys/simlib.v").write_text("module test; endmodule\n")
            (prefix / "fusecraft-yosys.json").write_text('{"abc":false}\n')
            package.copy_yosys_runtime(prefix, runtime, root / "Contents/Helpers")
            self.assertTrue((runtime / "bin/yosys").is_file())
            self.assertFalse((runtime / "bin/yosys-abc").exists())

    def test_package_version_follows_the_configured_build(self):
        with tempfile.TemporaryDirectory() as temporary:
            build = Path(temporary)
            cache = build / "CMakeCache.txt"
            cache.write_text("CMAKE_PROJECT_VERSION:STATIC=1.2.3\n")
            self.assertEqual(package.build_version(build), "1.2.3")
            self.assertEqual(package.build_version(build, "1.2.3"), "1.2.3")
            with self.assertRaisesRegex(ValueError, "must match"):
                package.build_version(build, "6.0.0")
            cache.write_text("CMAKE_PROJECT_VERSION:STATIC=\n")
            with self.assertRaises(ValueError):
                package.build_version(build)

    def setUp(self):
        self.now = datetime(2026, 1, 1, tzinfo=timezone.utc)
        self.cert = b"test signing certificate"
        self.digest = hashlib.sha1(self.cert).hexdigest().upper()
        self.profile = {
            "ExpirationDate": self.now + timedelta(days=30),
            "Platform": ["OSX"],
            "TeamIdentifier": ["EXAMPLETEAM"],
            "ApplicationIdentifierPrefix": ["OLDPREFIX1"],
            "DeveloperCertificates": [self.cert],
            "Entitlements": {
                "com.apple.application-identifier": "OLDPREFIX1.org.lincupl.LinCUPL",
                "com.apple.developer.team-identifier": "EXAMPLETEAM",
                "beta-reports-active": True,
            },
        }

    def entitlements(self, profile=None):
        return package.profile_entitlements(profile or self.profile, "org.lincupl.LinCUPL",
                                            "EXAMPLETEAM", self.digest, "app-store", self.now)

    def test_profile_prefix_need_not_equal_team(self):
        actual = self.entitlements()
        self.assertEqual(actual["com.apple.application-identifier"], "OLDPREFIX1.org.lincupl.LinCUPL")
        self.assertTrue(actual["beta-reports-active"])
        self.assertNotIn("com.apple.security.inherit", actual)
        self.assertNotIn("com.apple.security.get-task-allow", actual)
        # File > Print in the editor and the waveform window
        self.assertTrue(actual["com.apple.security.print"])

    def test_rejects_profile_for_another_app_or_team(self):
        for key, value in (("com.apple.application-identifier", "OLDPREFIX1.org.example.Other"),
                           ("com.apple.application-identifier", "OLDPREFIX1.*"),
                           ("com.apple.developer.team-identifier", "OTHERTEAM1")):
            with self.subTest(key=key, value=value):
                profile = deepcopy(self.profile)
                profile["Entitlements"][key] = value
                with self.assertRaises(ValueError):
                    self.entitlements(profile)

    def test_rejects_expired_wrong_platform_or_certificate(self):
        for key, value in (("ExpirationDate", self.now), ("Platform", ["iOS"]),
                           ("DeveloperCertificates", [b"another certificate"]),
                           ("TeamIdentifier", ["OTHERTEAM1"])):
            with self.subTest(key=key):
                profile = deepcopy(self.profile)
                profile[key] = value
                with self.assertRaises(ValueError):
                    self.entitlements(profile)

    def test_rejects_development_and_direct_distribution_profiles(self):
        for key, value in (("ProvisionedDevices", []), ("ProvisionsAllDevices", True)):
            profile = deepcopy(self.profile)
            profile[key] = value
            with self.assertRaises(ValueError):
                self.entitlements(profile)
        for key in ("get-task-allow", "com.apple.security.get-task-allow"):
            profile = deepcopy(self.profile)
            profile["Entitlements"][key] = True
            with self.assertRaises(ValueError):
                self.entitlements(profile)

    def test_build_numbers_increase_numerically(self):
        package.validate_version("1.1.0", "10", "9")
        package.validate_version("1.1.0", "10.1", "10")
        for version, build, previous in (("v1.1", "1", None), ("1.1.0", "0", None),
                                        ("1.1.0", "10000", None), ("1.1.0", "9", "10"),
                                        ("1.1.0", "10.0", "10")):
            with self.subTest(build=build, previous=previous), self.assertRaises(ValueError):
                package.validate_version(version, build, previous)

    def test_identity_requires_exact_unambiguous_match(self):
        name = "Apple Distribution: Example (EXAMPLETEAM)"
        with patch.object(package, "run", return_value=f'1) {self.digest} "{name}"'):
            self.assertEqual(package.identity_details(self.digest.lower()), (self.digest, name))
            self.assertEqual(package.identity_details(name), (self.digest, name))
            with self.assertRaises(ValueError):
                package.identity_details("Example")
        with patch.object(package, "run", return_value=f'1) {self.digest} "{name}"\n2) {"0" * 40} "{name}"'):
            with self.assertRaises(ValueError):
                package.identity_details(name)

    def test_sandbox_requires_sandbox_application_and_compliant_qt(self):
        args = SimpleNamespace(bundle_id="org.lincupl.LinCUPL", version="1.1.0", build_number="1",
                               previous_build_number=None, distribution="sandbox", identity="-",
                               team_id=None, profile=None, pkg=None)
        with tempfile.TemporaryDirectory() as temporary:
            build = Path(temporary)
            (build / "CMakeCache.txt").write_text("FUSECRAFT_APP_STORE:BOOL=OFF\n")
            with self.assertRaisesRegex(ValueError, "Qt"):
                package.signing_settings(args, build, {"appstore_compliant": False})
            with self.assertRaisesRegex(ValueError, "FUSECRAFT_APP_STORE"):
                package.signing_settings(args, build, {"appstore_compliant": True})
            (build / "CMakeCache.txt").write_text("FUSECRAFT_APP_STORE:BOOL=ON\n")
            entitlements, certificate = package.signing_settings(args, build, {"appstore_compliant": True})
            self.assertTrue(entitlements["com.apple.security.app-sandbox"])
            self.assertIsNone(certificate)
            args.distribution = "app-store"
            with self.assertRaisesRegex(ValueError, "requires"):
                package.signing_settings(args, build, {"appstore_compliant": True})


class QtSourceTests(unittest.TestCase):
    def test_source_access_without_embedded_archive(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            prefix, destination = root / "prefix", root / "bundle/Qt"
            recipe = prefix / "licenses/source"
            recipe.mkdir(parents=True)
            (prefix / "licenses/NOTICE").write_text("Qt and third-party notices\n")
            metadata = dict(package.CONFIG, source_url="https://example.org/exact-qt.tar.xz")
            (prefix / "fusecraft-qt.json").write_text(json.dumps(metadata))
            (recipe / "clang-acle.patch").write_text("compatibility patch\n")
            (recipe / "qtbase-source.tar.xz").write_bytes(b"source archive must stay outside the app")
            shutil.copy2(ROOT / "tools/macos-build-qt.py", recipe)
            shutil.copy2(ROOT / "cmake/macos-qt.json", recipe)

            package.qt_licenses(prefix, destination)
            instructions = (destination / "SOURCE.md").read_text()
            self.assertIn(metadata["source_url"], instructions)
            self.assertIn(metadata["sha256"], instructions)
            self.assertNotIn("@QT_", instructions)
            self.assertEqual((destination / "NOTICE").read_text(), "Qt and third-party notices\n")
            self.assertEqual((destination / "source/clang-acle.patch").read_text(), "compatibility patch\n")
            self.assertFalse(list(destination.rglob("*.tar.xz")))
            self.assertTrue((recipe / "qtbase-source.tar.xz").exists())
            result = subprocess.run([sys.executable, str(destination / "source/tools/macos-build-qt.py"),
                                     "--help"], cwd=root, capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stderr)

            (recipe / "clang-acle.patch").unlink()
            with self.assertRaisesRegex(RuntimeError, "clang-acle.patch"):
                package.qt_licenses(prefix, root / "missing-patch")


@unittest.skipUnless(sys.platform == "darwin", "requires Mach-O build tools")
class UniversalRpathTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="fusecraft rpaths ")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)

    def fixture(self, search_paths):
        slices = []
        for architecture, paths in search_paths.items():
            output = self.root / architecture
            command = ["xcrun", "clang", "-arch", architecture,
                       "-mmacosx-version-min=13.0", "-Wl,-headerpad_max_install_names"]
            command += ["-Wl,-rpath," + value for value in paths]
            command += ["-x", "c", "-", "-o", str(output)]
            subprocess.run(command, input="int main(void) { return 0; }\n",
                           text=True, capture_output=True, check=True)
            slices.append(output)
        binary = self.root / "universal helper"
        subprocess.run(["lipo", "-create", *map(str, slices), "-output", str(binary)],
                       capture_output=True, check=True)
        binary.chmod(0o751)
        return binary

    def check_slices(self, binary, expected):
        self.assertEqual(set(package.run("lipo", "-archs", binary, capture=True).split()),
                         {"arm64", "x86_64"})
        self.assertEqual(binary.stat().st_mode & 0o7777, 0o751)
        for architecture in ("arm64", "x86_64"):
            thin = self.root / (architecture + "-checked")
            package.run("lipo", binary, "-thin", architecture, "-output", thin)
            self.assertEqual(package.rpaths(thin), expected)
        subprocess.run(["codesign", "--force", "--sign", "-", str(binary)],
                       capture_output=True, check=True)
        subprocess.run(["codesign", "--verify", "--strict", str(binary)],
                       capture_output=True, check=True)
        subprocess.run([str(binary)], capture_output=True, check=True)

    def test_remove_architecture_specific_search_paths(self):
        binary = self.fixture({"arm64": ["/build/arm64/lib"],
                               "x86_64": ["/build/x86_64/lib"]})
        package.update_framework_rpaths(binary, uses_frameworks=False)
        self.check_slices(binary, set())

    def test_framework_search_path_missing_from_one_slice(self):
        wanted = "@executable_path/../Frameworks"
        binary = self.fixture({"arm64": [wanted], "x86_64": []})
        package.update_framework_rpaths(binary, uses_frameworks=True)
        self.check_slices(binary, {wanted})

    def test_failed_slice_edit_preserves_the_original_binary(self):
        binary = self.fixture({"arm64": ["/build/arm64/lib"],
                               "x86_64": ["/build/x86_64/lib"]})
        original = binary.read_bytes()
        mode = binary.stat().st_mode
        entries = set(self.root.iterdir())
        real_run = package.run
        edits = []

        def fail_second_edit(*args, **kwargs):
            if args[0] == "install_name_tool":
                edits.append(args)
                if len(edits) == 2:
                    raise subprocess.CalledProcessError(1, args)
            return real_run(*args, **kwargs)

        with patch.object(package, "run", side_effect=fail_second_edit):
            with self.assertRaises(subprocess.CalledProcessError):
                package.update_framework_rpaths(binary, uses_frameworks=False)
        self.assertEqual(len(edits), 2)
        self.assertEqual(binary.read_bytes(), original)
        self.assertEqual(binary.stat().st_mode, mode)
        self.assertEqual(set(self.root.iterdir()), entries)


if __name__ == "__main__":
    unittest.main()
