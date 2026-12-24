#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Exercise opt-in command links without touching installed applications."""
import importlib.util
import os
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("macos_package", ROOT / "tools/macos-package.py")
package = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(package)


@unittest.skipUnless(sys.platform == "darwin", "Uses macOS PlistBuddy")
class CommandLineInstallTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="fusecraft command links ")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name).resolve()
        self.contents = self.root / "App with spaces.app/Contents"
        self.resources = self.contents / "Resources"
        self.resources.mkdir(parents=True)
        self.binaries = self.contents / "MacOS"
        self.binaries.mkdir()
        self.destination = self.root / "commands with spaces"
        self.set_channel("direct")
        for tool in package.TOOLS:
            path = self.binaries / tool
            path.write_text("#!/bin/sh\nexit 0\n")
            path.chmod(0o755)
        package.command_line_installer(self.resources)
        self.installer = self.resources / "install-command-line-tools.sh"

    def set_channel(self, channel):
        value = {} if channel is None else {"FuseCraftDistributionChannel": channel}
        (self.contents / "Info.plist").write_bytes(plistlib.dumps(value))

    def install(self, directory=None):
        return subprocess.run([str(self.installer), str(directory or self.destination)],
                              text=True, capture_output=True, timeout=10)

    def test_removes_only_the_link_to_the_former_linsim(self):
        # Earlier versions shipped linsim beside the application and linked it too.
        self.destination.mkdir()
        (self.destination / "linsim").symlink_to(self.binaries / "linsim")
        other = self.root / "elsewhere"
        other.mkdir()
        (other / "linsim").symlink_to(self.root / "Other.app/Contents/MacOS/linsim")
        result = self.install()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse((self.destination / "linsim").is_symlink())
        self.assertTrue((self.destination / "fusecraft").is_symlink())
        result = self.install(other)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue((other / "linsim").is_symlink())

    def test_removes_only_the_link_to_the_former_lincupl(self):
        # Before the rename the application was lincupl, linked like the tools.
        self.destination.mkdir()
        (self.destination / "lincupl").symlink_to(self.binaries / "lincupl")
        other = self.root / "elsewhere"
        other.mkdir()
        (other / "lincupl").symlink_to(self.root / "Other.app/Contents/MacOS/lincupl")
        result = self.install()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse((self.destination / "lincupl").is_symlink())
        self.assertTrue((self.destination / "fusecraft").is_symlink())
        result = self.install(other)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue((other / "lincupl").is_symlink())

    def test_links_all_tools_and_repeated_install_preserves_them(self):
        first = self.install()
        self.assertEqual(first.returncode, 0, first.stderr)
        self.assertIn("Add this directory to PATH", first.stdout)
        inodes = {}
        for tool in package.TOOLS:
            path = self.destination / tool
            self.assertTrue(path.is_symlink())
            self.assertEqual(path.resolve(), self.binaries / tool)
            inodes[tool] = path.lstat().st_ino
        self.assertEqual(subprocess.run([str(self.destination / "cupl")]).returncode, 0)
        repeated = self.install()
        self.assertEqual(repeated.returncode, 0, repeated.stderr)
        self.assertEqual(inodes, {tool: (self.destination / tool).lstat().st_ino for tool in package.TOOLS})

    def test_late_conflict_leaves_everything_untouched(self):
        for kind in ("file", "directory", "dangling-link", "wrong-link"):
            with self.subTest(kind=kind):
                destination = self.root / kind
                destination.mkdir()
                conflict = destination / package.TOOLS[-1]
                if kind == "file":
                    conflict.write_text("keep this file")
                elif kind == "directory":
                    conflict.mkdir()
                elif kind == "dangling-link":
                    conflict.symlink_to(self.root / "missing")
                else:
                    conflict.symlink_to(self.binaries / "cupl")
                before = conflict.lstat()
                result = self.install(destination)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("Existing path left untouched", result.stderr)
                self.assertEqual(list(destination.iterdir()), [conflict])
                self.assertEqual(conflict.lstat(), before)

    def test_accepts_correct_relative_links(self):
        self.destination.mkdir()
        link = self.destination / "csim"
        target = os.path.relpath(self.binaries / "csim", self.destination)
        link.symlink_to(target)
        inode = link.lstat().st_ino
        result = self.install()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(os.readlink(link), target)
        self.assertEqual(link.lstat().st_ino, inode)

    def test_rejects_sandbox_store_and_unmarked_apps(self):
        for channel in ("sandbox", "app-store", None):
            with self.subTest(channel=channel):
                self.set_channel(channel)
                result = self.install()
                self.assertNotEqual(result.returncode, 0)
                self.assertFalse(self.destination.exists())

    def test_missing_tool_creates_no_links_or_destination(self):
        (self.binaries / package.TOOLS[-1]).unlink()
        result = self.install()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Missing executable", result.stderr)
        self.assertFalse(self.destination.exists())

    def test_invalid_destination_does_not_modify_existing_file(self):
        self.destination.write_text("keep directory placeholder")
        result = self.install()
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.destination.read_text(), "keep directory placeholder")
        result = subprocess.run([str(self.installer), ""], text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("must not be empty", result.stderr)


if __name__ == "__main__":
    unittest.main()
