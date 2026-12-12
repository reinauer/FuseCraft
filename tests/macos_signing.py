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
    def test_nested_simulator_executables_inherit_the_sandbox(self):
        contents = Path("LinCUPL.app/Contents")
        for relative in ("bin/iverilog", "bin/vvp", "lib/ivl/ivl", "lib/ivl/ivlpp", "lib/ivl/vhdlpp"):
            path = contents / "Helpers/iverilog" / relative
            self.assertEqual(package.helper_identifier(contents, path, "org.lincupl.LinCUPL"),
                             f"org.lincupl.LinCUPL.icarus.{path.name}")
        for relative in ("lib/ivl/system.vpi", "lib/ivl/vvp.tgt"):
            self.assertIsNone(package.helper_identifier(contents, contents / "Helpers/iverilog" / relative,
                                                        "org.lincupl.LinCUPL"))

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
            (build / "CMakeCache.txt").write_text("LINCUPL_APP_STORE:BOOL=OFF\n")
            with self.assertRaisesRegex(ValueError, "Qt"):
                package.signing_settings(args, build, {"appstore_compliant": False})
            with self.assertRaisesRegex(ValueError, "LINCUPL_APP_STORE"):
                package.signing_settings(args, build, {"appstore_compliant": True})
            (build / "CMakeCache.txt").write_text("LINCUPL_APP_STORE:BOOL=ON\n")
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
            (prefix / "lincupl-qt.json").write_text(json.dumps(metadata))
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


if __name__ == "__main__":
    unittest.main()
